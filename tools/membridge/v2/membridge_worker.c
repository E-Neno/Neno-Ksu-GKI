// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include "membridge_v2_common.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MEM_RW_DEV_PATH             "/dev/mem_rw"
#define MEM_RW_MAGIC                'M'
#define MEM_RW_BATCH_DATA_SIZE      256U
#define MEM_RW_BATCH_MAX            128U
#define MEM_RW_SESSION_ABI_VERSION  1U
#define MEM_RW_SESSION_MIN_LEASE_MS 1000U
#define MEM_RW_SESSION_MAX_LEASE_MS 30000U
#define MEMBRIDGE_SESSION_LEASE_MS  2000U
#define MEMBRIDGE_CHILD_GRACE_POLLS 200U
#define MEMBRIDGE_CHILD_KILL_POLLS  100U
#define MEMBRIDGE_CHILD_POLL_NS     10000000L

struct batch_read_req {
	int32_t pid;
	uint32_t count;
	uint64_t addrs[MEM_RW_BATCH_MAX];
	uint32_t sizes[MEM_RW_BATCH_MAX];
	uint8_t data[MEM_RW_BATCH_MAX * MEM_RW_BATCH_DATA_SIZE];
	int32_t status[MEM_RW_BATCH_MAX];
};

struct mem_rw_session_req {
	uint32_t version;
	uint32_t lease_ms;
	uint64_t session_id;
	uint64_t expires_at_boottime_ns;
	uint64_t flags;
	uint64_t reserved[2];
};

#define IOCTL_BATCH_READ _IO(MEM_RW_MAGIC, 3)
#define MEM_RW_BEGIN_SESSION \
	_IOWR(MEM_RW_MAGIC, 4, struct mem_rw_session_req)
#define MEM_RW_RENEW_SESSION \
	_IOWR(MEM_RW_MAGIC, 5, struct mem_rw_session_req)
#define MEM_RW_REVOKE_SESSION \
	_IOW(MEM_RW_MAGIC, 6, struct mem_rw_session_req)

_Static_assert(sizeof(struct batch_read_req) == 34824,
	       "batch_read_req ABI size mismatch");
_Static_assert(sizeof(struct mem_rw_session_req) == 48,
	       "mem_rw_session_req ABI size mismatch");

struct worker_config {
	const char *gateway_path;
	const char *socket_name;
	const char *socket_path;
	const char *token_path;
	uid_t gateway_uid;
	uid_t proxy_uid;
	int use_init_socket;
	int require_session_gate;
	int require_token_file;
	int allow_shared_uid_test;
	int allow_unconfined_test;
};

static void usage(const char *program)
{
	fprintf(stderr,
#ifdef MEMBRIDGE_V2_TESTING
		"Usage: %s --gateway PATH --unix-socket PATH --token-file PATH "
		"--gateway-uid UID --proxy-uid UID --require-session-gate "
		"--require-token-file"
		" [--test-allow-unconfined] [--test-allow-shared-uid]"
		"\n",
#else
		"Usage: %s\n",
#endif
		program);
}

#ifdef MEMBRIDGE_V2_TESTING
static int path_is_normalized_absolute(const char *path)
{
	size_t length;

	if (!path || path[0] != '/')
		return 0;
	length = strlen(path);
	if (length < 2 || path[length - 1] == '/' || strstr(path, "//") ||
	    strstr(path, "/./") || strstr(path, "/../") ||
	    !strcmp(path + length - 2, "/.") ||
	    (length >= 3 && !strcmp(path + length - 3, "/..")))
		return 0;
	return 1;
}
#endif

static int parse_arguments(int argc, char **argv, struct worker_config *config)
{
#ifdef MEMBRIDGE_V2_TESTING
	int index;

	memset(config, 0, sizeof(*config));
	for (index = 1; index < argc; index++) {
		if (!strcmp(argv[index], "--gateway") && index + 1 < argc) {
			config->gateway_path = argv[++index];
		} else if (!strcmp(argv[index], "--unix-socket") &&
			   index + 1 < argc) {
			config->socket_path = argv[++index];
		} else if (!strcmp(argv[index], "--token-file") &&
			   index + 1 < argc) {
			config->token_path = argv[++index];
		} else if (!strcmp(argv[index], "--gateway-uid") &&
			   index + 1 < argc) {
			if (membridge_v2_parse_uid(argv[++index],
						   &config->gateway_uid))
				return -1;
		} else if (!strcmp(argv[index], "--proxy-uid") &&
			   index + 1 < argc) {
			if (membridge_v2_parse_uid(argv[++index], &config->proxy_uid))
				return -1;
		} else if (!strcmp(argv[index], "--require-session-gate")) {
			config->require_session_gate = 1;
		} else if (!strcmp(argv[index], "--require-token-file")) {
			config->require_token_file = 1;
#ifdef MEMBRIDGE_V2_TESTING
		} else if (!strcmp(argv[index], "--test-allow-unconfined")) {
			config->allow_unconfined_test = 1;
		} else if (!strcmp(argv[index], "--test-allow-shared-uid")) {
			config->allow_shared_uid_test = 1;
#endif
		} else {
			return -1;
		}
	}
	if (!config->gateway_path || !config->socket_path || !config->token_path ||
	    !path_is_normalized_absolute(config->gateway_path) ||
	    !path_is_normalized_absolute(config->socket_path) ||
	    !path_is_normalized_absolute(config->token_path) ||
	    strlen(config->socket_path) >= sizeof(((struct sockaddr_un *)0)->sun_path) ||
	    !config->gateway_uid || !config->proxy_uid ||
	    !config->require_session_gate || !config->require_token_file)
		return -1;
	if (membridge_v2_validate_trusted_path(config->gateway_path) ||
	    membridge_v2_validate_trusted_path(config->socket_path) ||
	    membridge_v2_validate_trusted_path(config->token_path))
		return -1;
	if (config->gateway_uid == config->proxy_uid &&
	    !config->allow_shared_uid_test)
		return -1;
	if (config->gateway_uid != config->proxy_uid &&
	    config->allow_shared_uid_test)
		return -1;
	return 0;
#else
	(void)argv;
	memset(config, 0, sizeof(*config));
	if (argc != 1)
		return -1;
	config->gateway_path = MEMBRIDGE_V2_GATEWAY_PATH;
	config->socket_name = MEMBRIDGE_V2_INIT_SOCKET_NAME;
	config->socket_path = MEMBRIDGE_V2_INIT_SOCKET_PATH;
	config->token_path = MEMBRIDGE_V2_TOKEN_PATH;
	config->gateway_uid = (uid_t)MEMBRIDGE_V2_GATEWAY_UID;
	config->proxy_uid = (uid_t)MEMBRIDGE_V2_PROXY_UID;
	config->use_init_socket = 1;
	config->require_session_gate = 1;
	config->require_token_file = 1;
	return 0;
#endif
}

static int validate_root_parent(const char *path)
{
	char parent[PATH_MAX];
	const char *separator;
	struct stat status;
	size_t length;

	if (!path || path[0] != '/')
		return -EINVAL;
	separator = strrchr(path, '/');
	if (!separator || separator == path)
		return -EINVAL;
	length = (size_t)(separator - path);
	if (length >= sizeof(parent))
		return -ENAMETOOLONG;
	memcpy(parent, path, length);
	parent[length] = '\0';
	if (lstat(parent, &status) < 0)
		return -errno;
	if (!S_ISDIR(status.st_mode) || status.st_uid != 0 ||
	    (status.st_mode & 022))
		return -EPERM;
	return 0;
}

static int open_gateway_executable(const char *path)
{
	struct stat status;
	int fd;
	int ret;

	ret = validate_root_parent(path);
	if (ret)
		return ret;
	fd = open(path, O_PATH | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &status) < 0) {
		ret = -errno;
		goto error;
	}
	if (!S_ISREG(status.st_mode) || status.st_uid != 0 ||
	    (status.st_mode & 022) || !(status.st_mode & 0111)) {
		ret = -EPERM;
		goto error;
	}
	return fd;

error:
	close(fd);
	return ret;
}

static void launch_gateway(const struct worker_config *config, int control_fd,
			   pid_t worker_pid)
{
	char control_text[32];
	char pid_text[32];
#ifdef MEMBRIDGE_V2_TESTING
	char uid_text[32];
#endif
	char *arguments[12];
	char *environment[] = { NULL };
	int argument_count = 0;
	int executable_fd;

	if (membridge_v2_prepare_gateway_exec_fds(control_fd))
		_exit(126);
	if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) < 0 ||
	    getppid() != worker_pid)
		_exit(126);
	executable_fd = open_gateway_executable(config->gateway_path);
	if (executable_fd < 0)
		_exit(126);
	if (snprintf(control_text, sizeof(control_text), "%d",
		     MEMBRIDGE_V2_GATEWAY_CONTROL_FD) >=
			     (int)sizeof(control_text) ||
	    snprintf(pid_text, sizeof(pid_text), "%d", (int)worker_pid) >=
		    (int)sizeof(pid_text)
#ifdef MEMBRIDGE_V2_TESTING
	    ||
	    snprintf(uid_text, sizeof(uid_text), "%u",
		     (unsigned int)config->gateway_uid) >= (int)sizeof(uid_text))
#else
	    )
#endif
		_exit(126);
	arguments[argument_count++] = (char *)"membridge_gateway";
	arguments[argument_count++] = (char *)"--control-fd";
	arguments[argument_count++] = control_text;
	arguments[argument_count++] = (char *)"--worker-pid";
	arguments[argument_count++] = pid_text;
#ifdef MEMBRIDGE_V2_TESTING
	arguments[argument_count++] = (char *)"--gateway-uid";
	arguments[argument_count++] = uid_text;
	arguments[argument_count++] = (char *)"--unix-socket";
	arguments[argument_count++] = (char *)config->socket_path;
	if (config->allow_unconfined_test)
		arguments[argument_count++] = (char *)"--test-allow-unconfined";
#endif
	arguments[argument_count] = NULL;
	(void)syscall(SYS_execveat, executable_fd, "", arguments, environment,
		      AT_EMPTY_PATH);
	_exit(126);
}

static int harden_root_worker_before_fork(void)
{
	struct rlimit core_limit = {
		.rlim_cur = 0,
		.rlim_max = 0,
	};

	if (getuid() != 0 || geteuid() != 0 || getgid() != 0 || getegid() != 0)
		return -EPERM;
	if (setrlimit(RLIMIT_CORE, &core_limit) < 0 ||
	    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
		return -errno;
	return 0;
}

static int sanitize_worker_fds(int preserved_fd)
{
	int kept_fds[] = {
		STDIN_FILENO,
		STDOUT_FILENO,
		STDERR_FILENO,
		-1,
	};
	size_t kept_count = 3;
	int null_fd;
	int fd;
	int ret;

	null_fd = open("/dev/null", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (null_fd < 0)
		return -errno;
	for (fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++) {
		if (fcntl(fd, F_GETFD) >= 0)
			continue;
		if (errno != EBADF || dup3(null_fd, fd, 0) < 0) {
			ret = -errno;
			if (null_fd > STDERR_FILENO)
				close(null_fd);
			return ret;
		}
	}
	if (null_fd > STDERR_FILENO)
		close(null_fd);
	if (preserved_fd >= 0) {
		if (preserved_fd <= STDERR_FILENO)
			return -EINVAL;
		kept_fds[kept_count++] = preserved_fd;
	}
	return membridge_v2_close_fds_except(kept_fds, kept_count);
}

static int harden_root_worker_after_exec(void)
{
	int no_new_privs;

	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
	    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
		return -errno;
	no_new_privs = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
	if (no_new_privs < 0)
		return -errno;
	if (no_new_privs != 1)
		return -EPERM;
	return membridge_v2_restrict_worker_capabilities();
}

static int read_token_file(const char *path,
			   uint8_t token[MEMBRIDGE_TOKEN_SIZE])
{
	struct stat status;
	uint8_t extra;
	ssize_t read_size;
	size_t done = 0;
	int fd;
	int ret;

	ret = validate_root_parent(path);
	if (ret)
		return ret;
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &status) < 0) {
		ret = -errno;
		goto out;
	}
	if (!S_ISREG(status.st_mode) || status.st_uid != 0 ||
	    (status.st_mode & 077) ||
	    status.st_size != (off_t)MEMBRIDGE_TOKEN_SIZE) {
		ret = -EPERM;
		goto out;
	}
	while (done < MEMBRIDGE_TOKEN_SIZE) {
		read_size = read(fd, token + done, MEMBRIDGE_TOKEN_SIZE - done);
		if (read_size < 0) {
			if (errno == EINTR)
				continue;
			ret = -errno;
			goto out;
		}
		if (!read_size) {
			ret = -EINVAL;
			goto out;
		}
		done += (size_t)read_size;
	}
	do {
		read_size = read(fd, &extra, 1);
	} while (read_size < 0 && errno == EINTR);
	if (read_size < 0)
		ret = -errno;
	else if (read_size)
		ret = -EFBIG;
	else if (membridge_v2_bytes_are_zero(token, MEMBRIDGE_TOKEN_SIZE))
		ret = -EINVAL;
	else
		ret = 0;
out:
	close(fd);
	if (ret)
		membridge_v2_wipe(token, MEMBRIDGE_TOKEN_SIZE);
	return ret;
}

static int open_mem_device(void)
{
	struct stat status;
	int fd;
	int flags;
	int ret;

	fd = open(MEM_RW_DEV_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &status) < 0) {
		ret = -errno;
		close(fd);
		return ret;
	}
	flags = fcntl(fd, F_GETFL);
	if (flags < 0) {
		ret = -errno;
		close(fd);
		return ret;
	}
	if (!S_ISCHR(status.st_mode) || status.st_uid != 0 ||
	    (flags & O_ACCMODE) != O_RDONLY) {
		close(fd);
		return -EPERM;
	}
	return fd;
}

#ifdef MEMBRIDGE_V2_TESTING
static int create_unix_listener(const char *path, uid_t proxy_uid,
				int *path_created)
{
	struct sockaddr_un address;
	int bound = 0;
	int fd;
	int ret;

	*path_created = 0;
	ret = validate_root_parent(path);
	if (ret)
		return ret;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	memcpy(address.sun_path, path, strlen(path) + 1);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
		ret = -errno;
		goto error;
	}
	bound = 1;
	*path_created = 1;
	if (chown(path, proxy_uid, proxy_uid) < 0 || chmod(path, 0600) < 0 ||
	    listen(fd, 4) < 0) {
		ret = -errno;
		goto error;
	}
	ret = membridge_v2_validate_listener_fd(
		fd, path, proxy_uid, proxy_uid, MEMBRIDGE_V2_SOCKET_MODE, 1);
	if (ret)
		goto error;
	return fd;

error:
	close(fd);
	if (bound && !unlink(path))
		*path_created = 0;
	return ret;
}
#endif

static int revoke_mem_session(int mem_fd, uint64_t session_id);

static int begin_mem_session(int mem_fd, struct mem_rw_session_req *session)
{
	int revoke_ret = 0;

	memset(session, 0, sizeof(*session));
	session->version = MEM_RW_SESSION_ABI_VERSION;
	session->lease_ms = MEMBRIDGE_SESSION_LEASE_MS;
	if (ioctl(mem_fd, MEM_RW_BEGIN_SESSION, session) < 0)
		return -errno;
	if (session->version != MEM_RW_SESSION_ABI_VERSION ||
	    session->lease_ms < MEM_RW_SESSION_MIN_LEASE_MS ||
	    session->lease_ms > MEM_RW_SESSION_MAX_LEASE_MS ||
	    !session->session_id || !session->expires_at_boottime_ns ||
	    session->flags || session->reserved[0] || session->reserved[1]) {
		if (session->session_id)
			revoke_ret = revoke_mem_session(mem_fd, session->session_id);
		return revoke_ret ? revoke_ret : -EPROTO;
	}
	return 0;
}

static int revoke_mem_session(int mem_fd, uint64_t session_id)
{
	struct mem_rw_session_req session = {
		.version = MEM_RW_SESSION_ABI_VERSION,
		.session_id = session_id,
	};
	int ret = 0;

	if (ioctl(mem_fd, MEM_RW_REVOKE_SESSION, &session) < 0)
		ret = -errno;
	membridge_v2_wipe(&session, sizeof(session));
	return ret;
}

static int require_session_gate(int mem_fd)
{
	struct mem_rw_session_req session;
	int revoke_ret;
	int ret;

	ret = begin_mem_session(mem_fd, &session);
	if (ret) {
		membridge_v2_wipe(&session, sizeof(session));
		return ret == -ENOTTY ? -EOPNOTSUPP : ret;
	}
	revoke_ret = revoke_mem_session(mem_fd, session.session_id);
	membridge_v2_wipe(&session, sizeof(session));
	return revoke_ret;
}

static int validate_batch_request(const uint8_t *payload, size_t size,
				  uint16_t *count)
{
	uint16_t item_count;
	size_t expected;
	uint16_t index;

	if (!payload || !count || size < MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE)
		return -EINVAL;
	item_count = membridge_load_be16(payload + 4);
	if (!membridge_load_be32(payload) ||
	    membridge_load_be32(payload) > INT32_MAX || !item_count ||
	    item_count > MEMBRIDGE_MAX_BATCH || membridge_load_be16(payload + 6))
		return -EINVAL;
	expected = MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE +
		   (size_t)item_count * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE;
	if (size != expected)
		return -EINVAL;
	for (index = 0; index < item_count; index++) {
		const uint8_t *item = payload +
			MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE +
			(size_t)index * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE;
		uint64_t address = membridge_load_be64(item);
		uint16_t read_size = membridge_load_be16(item + 8);

		if (!read_size || read_size > MEMBRIDGE_MAX_READ_SIZE ||
		    membridge_load_be16(item + 10) ||
		    address > UINT64_MAX - read_size)
			return -EINVAL;
	}
	*count = item_count;
	return 0;
}

static int build_batch_response(int mem_fd, const uint8_t *payload,
				size_t payload_size, uint8_t *response,
				size_t *response_size,
				struct batch_read_req *request)
{
	uint16_t count;
	size_t used = MEMBRIDGE_V2_BATCH_RESPONSE_BASE_SIZE;
	uint16_t index;
	int ret;

	ret = validate_batch_request(payload, payload_size, &count);
	if (ret)
		return ret;
	memset(request, 0, sizeof(*request));
	request->pid = (int32_t)membridge_load_be32(payload);
	request->count = count;
	for (index = 0; index < count; index++) {
		const uint8_t *item = payload +
			MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE +
			(size_t)index * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE;

		request->addrs[index] = membridge_load_be64(item);
		request->sizes[index] = membridge_load_be16(item + 8);
	}
	if (ioctl(mem_fd, IOCTL_BATCH_READ, request) < 0)
		return -errno;
	membridge_store_be16(response, count);
	membridge_store_be16(response + 2, 0);
	for (index = 0; index < count; index++) {
		int32_t item_status = request->status[index];
		uint16_t data_size = 0;
		uint8_t *item = response + used;

		if (item_status < -MEMBRIDGE_V2_MAX_ERRNO) {
			item_status = -EIO;
		} else if (item_status >= 0) {
			if ((uint32_t)item_status > request->sizes[index] ||
			    (uint32_t)item_status > MEMBRIDGE_MAX_READ_SIZE)
				item_status = -EIO;
			else
				data_size = (uint16_t)item_status;
		}
		membridge_store_be32(item, (uint32_t)item_status);
		membridge_store_be16(item + 4, data_size);
		membridge_store_be16(item + 6, 0);
		used += MEMBRIDGE_V2_BATCH_RESPONSE_ITEM_SIZE;
		if (data_size) {
			memcpy(response + used,
			       &request->data[(size_t)index * MEM_RW_BATCH_DATA_SIZE],
			       data_size);
			used += data_size;
		}
	}
	*response_size = used;
	return 0;
}

static int run_batch_read(int mem_fd, const uint8_t *request,
			  size_t request_size, uint8_t *response,
			  size_t *response_size, struct batch_read_req *batch,
			  int *session_fatal)
{
	struct mem_rw_session_req session;
	int revoke_ret;
	int ret;

	*session_fatal = 0;
	ret = begin_mem_session(mem_fd, &session);
	if (ret) {
		*session_fatal = 1;
		return ret;
	}
	ret = build_batch_response(mem_fd, request, request_size, response,
				   response_size, batch);
	revoke_ret = revoke_mem_session(mem_fd, session.session_id);
	membridge_v2_wipe(&session, sizeof(session));
	if (revoke_ret) {
		*session_fatal = 1;
		return revoke_ret;
	}
	return ret;
}

static int worker_loop(int control_fd, int mem_fd, pid_t gateway_pid,
		       uid_t gateway_uid)
{
	uint8_t request[MEMBRIDGE_V2_RUNTIME_REQUEST_MAX_SIZE];
	uint8_t response[MEMBRIDGE_V2_RUNTIME_RESPONSE_MAX_SIZE];
	struct batch_read_req *batch;
	int result = 0;

	batch = calloc(1, sizeof(*batch));
	if (!batch)
		return -ENOMEM;
	membridge_v2_interrupt_fd = control_fd;
	while (!membridge_v2_stop_requested) {
		struct membridge_v2_peer_cred credentials;
		struct membridge_v2_runtime_header header;
		size_t response_size = 0;
		uint16_t batch_count;
		int session_fatal = 0;
		ssize_t read_size;
		int ret;

		read_size = membridge_v2_recv_packet(
			control_fd, request, sizeof(request),
			MEMBRIDGE_V2_CONTROL_TIMEOUT_MS, &credentials);
		if (read_size == -ETIMEDOUT)
			continue;
		if (read_size < 0) {
			result = (int)read_size;
			break;
		}
		if (!membridge_v2_peer_matches(&credentials, gateway_pid,
					       gateway_uid, gateway_uid)) {
			result = -EACCES;
			break;
		}
		ret = membridge_v2_decode_runtime_header(
			request, (size_t)read_size, MEMBRIDGE_V2_BATCH_REQUEST,
			&header);
		if (ret) {
			result = ret;
			break;
		}
		ret = validate_batch_request(
			request + MEMBRIDGE_V2_RUNTIME_HEADER_SIZE,
			header.payload_size, &batch_count);
		if (ret || !batch_count) {
			result = -EPROTO;
			break;
		}
		ret = run_batch_read(
			mem_fd, request + MEMBRIDGE_V2_RUNTIME_HEADER_SIZE,
			header.payload_size,
			response + MEMBRIDGE_V2_RUNTIME_HEADER_SIZE,
			&response_size, batch, &session_fatal);
		if (session_fatal) {
			result = ret;
			break;
		}
		if (ret)
			response_size = 0;
		membridge_v2_encode_runtime_header(
			response, MEMBRIDGE_V2_BATCH_RESPONSE, header.request_id,
			(uint32_t)response_size, ret);
		ret = membridge_v2_send_packet(
			control_fd, response,
			MEMBRIDGE_V2_RUNTIME_HEADER_SIZE + response_size);
		membridge_v2_wipe(request, sizeof(request));
		membridge_v2_wipe(response, sizeof(response));
		membridge_v2_wipe(batch, sizeof(*batch));
		if (ret) {
			result = ret;
			break;
		}
	}
	membridge_v2_interrupt_fd = -1;
	membridge_v2_wipe(request, sizeof(request));
	membridge_v2_wipe(response, sizeof(response));
	membridge_v2_wipe(batch, sizeof(*batch));
	free(batch);
	return result;
}

static int reap_gateway(pid_t pid, int terminate)
{
	const struct timespec delay = {
		.tv_sec = 0,
		.tv_nsec = MEMBRIDGE_CHILD_POLL_NS,
	};
	unsigned int attempts = MEMBRIDGE_CHILD_GRACE_POLLS;
	int phase;

	if (terminate && kill(pid, SIGTERM) < 0 && errno != ESRCH)
		return -errno;
	for (phase = 0; phase < 2; phase++) {
		unsigned int index;

		for (index = 0; index < attempts; index++) {
			pid_t waited = waitpid(pid, NULL, WNOHANG);

			if (waited == pid)
				return 0;
			if (waited < 0) {
				if (errno == EINTR)
					continue;
				if (errno == ECHILD)
					return 0;
				return -errno;
			}
			(void)nanosleep(&delay, NULL);
		}
		if (kill(pid, SIGKILL) < 0 && errno != ESRCH)
			return -errno;
		attempts = MEMBRIDGE_CHILD_KILL_POLLS;
	}
	return -ETIMEDOUT;
}

static int random_nonzero(uint8_t *data, size_t size)
{
	int ret;

	do {
		ret = membridge_v2_fill_random(data, size);
		if (ret)
			return ret;
	} while (membridge_v2_bytes_are_zero(data, size));
	return 0;
}

int main(int argc, char **argv)
{
	static const uint8_t zero_nonce[MEMBRIDGE_V2_NONCE_SIZE];
	struct membridge_v2_bootstrap bootstrap;
	struct worker_config config;
	uint8_t bootstrap_packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE];
	uint8_t token[MEMBRIDGE_TOKEN_SIZE];
	pid_t gateway_pid = -1;
	pid_t worker_pid;
	int channels[2] = { -1, -1 };
	int listener_fd = -1;
	int mem_fd = -1;
	int socket_created = 0;
	int cleanup_failed = 0;
	int result_reported = 0;
	int final_status;
	int reap_result;
	int result;

	memset(&bootstrap, 0, sizeof(bootstrap));
	memset(bootstrap_packet, 0, sizeof(bootstrap_packet));
	memset(token, 0, sizeof(token));
	if (parse_arguments(argc, argv, &config)) {
		usage(argv[0]);
		return 2;
	}
	umask(077);
	result = 0;
	if (config.use_init_socket)
		result = membridge_v2_adopt_init_socket(
			config.socket_name, config.socket_path, config.proxy_uid,
			config.proxy_uid, MEMBRIDGE_V2_SOCKET_MODE, &listener_fd);
#ifndef MEMBRIDGE_V2_TESTING
	if (!result && clearenv() < 0)
		result = -errno;
#endif
	if (!result)
		result = sanitize_worker_fds(listener_fd);
	if (!result)
		result = membridge_v2_install_signal_handlers();
	if (!result)
		result = harden_root_worker_before_fork();
	if (!result)
		result = membridge_v2_validate_selinux(
			MEMBRIDGE_V2_WORKER_DOMAIN, config.allow_unconfined_test);
	if (result) {
		errno = -result;
		perror("membridge-v2: worker security check");
		result_reported = 1;
		goto cleanup;
	}
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, channels) < 0 ||
	    membridge_v2_enable_passcred(channels[0]) ||
	    membridge_v2_enable_passcred(channels[1])) {
		result = errno ? -errno : -EIO;
		perror("membridge-v2: control socketpair");
		goto cleanup;
	}
	worker_pid = getpid();
	gateway_pid = fork();
	if (gateway_pid < 0) {
		result = -errno;
		perror("membridge-v2: fork gateway");
		goto cleanup;
	}
	if (!gateway_pid) {
		close(channels[0]);
		launch_gateway(&config, channels[1], worker_pid);
	}
	close(channels[1]);
	channels[1] = -1;
	membridge_v2_interrupt_fd = channels[0];
	result = membridge_v2_receive_status(
		channels[0], MEMBRIDGE_V2_EXEC_READY,
		MEMBRIDGE_V2_STARTUP_TIMEOUT_MS, gateway_pid, config.gateway_uid,
		config.gateway_uid, zero_nonce, &final_status);
	membridge_v2_interrupt_fd = -1;
	if (!result && final_status)
		result = final_status;
	if (!result)
		result = membridge_v2_verify_peer_process(
			gateway_pid, config.gateway_uid, config.gateway_uid,
			MEMBRIDGE_V2_GATEWAY_DOMAIN, config.allow_unconfined_test);
	if (result) {
		errno = -result;
		perror("membridge-v2: gateway exec security check");
		goto cleanup;
	}
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	result = harden_root_worker_after_exec();
	if (result)
		goto startup_error;
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	mem_fd = open_mem_device();
	if (mem_fd < 0) {
		result = mem_fd;
		mem_fd = -1;
		goto startup_error;
	}
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	result = require_session_gate(mem_fd);
	if (result)
		goto startup_error;
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	result = read_token_file(config.token_path, token);
	if (result)
		goto startup_error;
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	if (config.use_init_socket)
		result = membridge_v2_activate_listener(
			listener_fd, config.socket_path, config.proxy_uid,
			config.proxy_uid, MEMBRIDGE_V2_SOCKET_MODE);
#ifdef MEMBRIDGE_V2_TESTING
	else {
		listener_fd = create_unix_listener(
			config.socket_path, config.proxy_uid, &socket_created);
		result = listener_fd < 0 ? listener_fd : 0;
		if (listener_fd < 0)
			listener_fd = -1;
	}
#endif
	if (result)
		goto startup_error;
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	membridge_v2_interrupt_fd = channels[0];
	if (membridge_v2_stop_requested) {
		membridge_v2_interrupt_fd = -1;
		result = -EINTR;
		goto cleanup;
	}
	bootstrap.worker_pid = worker_pid;
	bootstrap.gateway_uid = config.gateway_uid;
	bootstrap.proxy_uid = config.proxy_uid;
	bootstrap.flags = MEMBRIDGE_V2_FLAG_UNIX_LISTENER;
	if (config.allow_shared_uid_test)
		bootstrap.flags |= MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST;
	bootstrap.capabilities = MEMBRIDGE_V2_REQUIRED_CAPABILITIES;
	bootstrap.port = 0;
	result = random_nonzero(bootstrap.nonce, sizeof(bootstrap.nonce));
	if (result)
		goto startup_error;
	memcpy(bootstrap.token, token, sizeof(token));
	membridge_v2_encode_bootstrap(bootstrap_packet, &bootstrap);
	result = membridge_v2_send_packet_with_fd(
		channels[0], bootstrap_packet, sizeof(bootstrap_packet), listener_fd);
	membridge_v2_wipe(bootstrap_packet, sizeof(bootstrap_packet));
	membridge_v2_wipe(token, sizeof(token));
	membridge_v2_wipe(bootstrap.token, sizeof(bootstrap.token));
	close(listener_fd);
	listener_fd = -1;
	if (result) {
		membridge_v2_interrupt_fd = -1;
		goto startup_error;
	}
	result = membridge_v2_receive_status(
		channels[0], MEMBRIDGE_V2_FINAL_READY,
		MEMBRIDGE_V2_STARTUP_TIMEOUT_MS, gateway_pid, config.gateway_uid,
		config.gateway_uid, bootstrap.nonce, &final_status);
	membridge_v2_interrupt_fd = -1;
	if (!result && final_status)
		result = final_status;
	if (result)
		goto startup_error;
	if (membridge_v2_stop_requested) {
		result = -EINTR;
		goto cleanup;
	}
	{
		pid_t waited;

		do {
			waited = waitpid(gateway_pid, NULL, WNOHANG);
		} while (waited < 0 && errno == EINTR &&
			 !membridge_v2_stop_requested);
		if (membridge_v2_stop_requested) {
			result = -EINTR;
			goto cleanup;
		}

		if (waited == gateway_pid) {
			gateway_pid = -1;
			result = -ECHILD;
			goto startup_error;
		}
		if (waited < 0) {
			if (errno == ECHILD)
				gateway_pid = -1;
			result = -errno;
			goto startup_error;
		}
	}
	fprintf(stderr,
		"membridge-v2: root worker ready (gateway pid %d, session gate on, "
		"exec/domain split on)\n",
		(int)gateway_pid);
	result = worker_loop(channels[0], mem_fd, gateway_pid,
			     config.gateway_uid);
	if (!membridge_v2_stop_requested && !result)
		result = -ECHILD;
	goto cleanup;

startup_error:
	if (!membridge_v2_stop_requested) {
		errno = -result;
		perror("membridge-v2: startup");
	}
cleanup:
	membridge_v2_interrupt_fd = -1;
	membridge_v2_wipe(&bootstrap, sizeof(bootstrap));
	membridge_v2_wipe(bootstrap_packet, sizeof(bootstrap_packet));
	membridge_v2_wipe(token, sizeof(token));
	if (listener_fd >= 0)
		close(listener_fd);
	if (channels[0] >= 0)
		close(channels[0]);
	if (channels[1] >= 0)
		close(channels[1]);
	if (mem_fd >= 0)
		close(mem_fd);
	if (gateway_pid > 0) {
		reap_result = reap_gateway(gateway_pid, 1);
		if (reap_result && !result)
			result = reap_result;
	}
	if (socket_created && unlink(config.socket_path) < 0 && errno != ENOENT) {
		cleanup_failed = 1;
		if (!result)
			result = -errno;
		perror("membridge-v2: unlink control socket");
	}
	if (result && !result_reported && !membridge_v2_stop_requested) {
		errno = -result;
		perror("membridge-v2: worker");
	}
	return cleanup_failed || (result && !membridge_v2_stop_requested) ? 1 : 0;
}
