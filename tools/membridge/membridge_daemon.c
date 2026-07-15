// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <inttypes.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "membridge_protocol.h"

#define MEM_RW_DEV_PATH             "/dev/mem_rw"
#define MEM_RW_MAGIC                'M'
#define MEM_RW_BATCH_DATA_SIZE      256U
#define MEM_RW_BATCH_MAX            128U
#define MEM_RW_SESSION_ABI_VERSION  1U
#define MEM_RW_SESSION_MIN_LEASE_MS 1000U
#define MEM_RW_SESSION_MAX_LEASE_MS 30000U
#define MEMBRIDGE_SESSION_LEASE_MS  2000U
#define MEMBRIDGE_IDLE_TIMEOUT_SEC  30
#define MEMBRIDGE_STARTUP_TIMEOUT_MS 5000
#define MEMBRIDGE_CHILD_GRACE_POLLS 200U
#define MEMBRIDGE_CHILD_KILL_POLLS  100U
#define MEMBRIDGE_CHILD_POLL_NS     10000000L
#define MEMBRIDGE_DEFAULT_TOKEN     "/data/local/tmp/membridge.token"
#define MEMBRIDGE_DEFAULT_UID       9999U
#define INTERNAL_STATUS_SIZE        4U
#define BATCH_REQUEST_BASE_SIZE     8U
#define BATCH_REQUEST_ITEM_SIZE     12U
#define BATCH_RESPONSE_BASE_SIZE    4U
#define BATCH_RESPONSE_ITEM_SIZE    8U
#define BATCH_REQUEST_MAX_SIZE      \
	(BATCH_REQUEST_BASE_SIZE + MEMBRIDGE_MAX_BATCH * BATCH_REQUEST_ITEM_SIZE)
#define BATCH_RESPONSE_MAX_SIZE     \
	(BATCH_RESPONSE_BASE_SIZE + \
	 MEMBRIDGE_MAX_BATCH * (BATCH_RESPONSE_ITEM_SIZE + MEMBRIDGE_MAX_READ_SIZE))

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

static volatile sig_atomic_t stop_requested;
static volatile sig_atomic_t interrupt_fd = -1;

static void wipe_bytes(void *data, size_t size)
{
	volatile uint8_t *p = data;

	while (size--)
		*p++ = 0;
}

static void handle_termination_signal(int signo)
{
	int saved_errno = errno;
	int fd;

	(void)signo;
	stop_requested = 1;
	fd = interrupt_fd;
	interrupt_fd = -1;
	if (fd >= 0)
		close(fd);
	errno = saved_errno;
}

static int install_signal_handlers(void)
{
	struct sigaction action;

	memset(&action, 0, sizeof(action));
	action.sa_handler = handle_termination_signal;
	sigemptyset(&action.sa_mask);
	sigaddset(&action.sa_mask, SIGTERM);
	sigaddset(&action.sa_mask, SIGINT);
	sigaddset(&action.sa_mask, SIGHUP);
	if (sigaction(SIGTERM, &action, NULL) < 0 ||
	    sigaction(SIGINT, &action, NULL) < 0 ||
	    sigaction(SIGHUP, &action, NULL) < 0)
		return -1;

	memset(&action, 0, sizeof(action));
	action.sa_handler = SIG_IGN;
	sigemptyset(&action.sa_mask);
	return sigaction(SIGPIPE, &action, NULL);
}

static int write_all(int fd, const void *data, size_t size)
{
	const uint8_t *p = data;

	while (size) {
		ssize_t nr = send(fd, p, size, MSG_NOSIGNAL);

		if (nr < 0) {
			if (errno == EINTR && !stop_requested)
				continue;
			return -errno;
		}
		if (!nr)
			return -EPIPE;
		p += nr;
		size -= (size_t)nr;
	}
	return 0;
}

static int read_exact(int fd, void *data, size_t size)
{
	uint8_t *p = data;
	size_t done = 0;

	while (done < size) {
		ssize_t nr = read(fd, p + done, size - done);

		if (nr < 0) {
			if (errno == EINTR && !stop_requested)
				continue;
			return -errno;
		}
		if (!nr)
			return done ? -ECONNRESET : 0;
		done += (size_t)nr;
	}
	return 1;
}

static int write_file_all(int fd, const void *data, size_t size)
{
	const uint8_t *p = data;

	while (size) {
		ssize_t nr = write(fd, p, size);

		if (nr < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (!nr)
			return -EIO;
		p += nr;
		size -= (size_t)nr;
	}
	return 0;
}

static int constant_time_equal(const uint8_t *a, const uint8_t *b,
			       size_t size)
{
	uint8_t difference = 0;

	while (size--)
		difference |= *a++ ^ *b++;
	return difference == 0;
}

static int fill_random(uint8_t *data, size_t size)
{
	size_t done = 0;

	while (done < size) {
		ssize_t nr = getrandom(data + done, size - done, 0);

		if (nr < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		done += (size_t)nr;
	}
	return 0;
}

static int read_token_file(const char *path, uint8_t token[MEMBRIDGE_TOKEN_SIZE])
{
	struct stat st;
	uint8_t extra;
	ssize_t nr;
	int fd;
	int ret;

	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &st) < 0) {
		ret = -errno;
		goto out;
	}
	if (!S_ISREG(st.st_mode) || st.st_uid != 0 || (st.st_mode & 077)) {
		ret = -EPERM;
		goto out;
	}

	ret = read_exact(fd, token, MEMBRIDGE_TOKEN_SIZE);
	if (ret != 1) {
		ret = ret < 0 ? ret : -EINVAL;
		goto out;
	}
	nr = read(fd, &extra, 1);
	if (nr < 0)
		ret = -errno;
	else
		ret = nr ? -EFBIG : 0;
out:
	close(fd);
	return ret;
}

static int create_token_file(const char *path,
			     uint8_t token[MEMBRIDGE_TOKEN_SIZE])
{
	int fd;
	int ret;

	ret = fill_random(token, MEMBRIDGE_TOKEN_SIZE);
	if (ret)
		return ret;

	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
		  0600);
	if (fd < 0)
		return -errno;
	ret = write_file_all(fd, token, MEMBRIDGE_TOKEN_SIZE);
	if (!ret && fsync(fd) < 0)
		ret = -errno;
	if (close(fd) < 0 && !ret)
		ret = -errno;
	if (ret)
		unlink(path);
	return ret;
}

static int load_token(const char *path, uint8_t token[MEMBRIDGE_TOKEN_SIZE],
			      int require_existing)
{
	int ret = read_token_file(path, token);

	if (require_existing || ret != -ENOENT)
		return ret;
	ret = create_token_file(path, token);
	if (ret == -EEXIST)
		ret = read_token_file(path, token);
	return ret;
}

static void encode_header(uint8_t header[MEMBRIDGE_HEADER_SIZE],
			  uint16_t command, uint32_t request_id,
			  uint32_t payload_size, int32_t status)
{
	membridge_store_be32(header, MEMBRIDGE_MAGIC);
	membridge_store_be16(header + 4, MEMBRIDGE_PROTOCOL_VERSION);
	membridge_store_be16(header + 6, command);
	membridge_store_be32(header + 8, request_id);
	membridge_store_be32(header + 12, payload_size);
	membridge_store_be32(header + 16, (uint32_t)status);
}

static int send_response(int fd, uint16_t command, uint32_t request_id,
			 int32_t status, const void *payload,
			 uint32_t payload_size)
{
	uint8_t header[MEMBRIDGE_HEADER_SIZE];
	int ret;

	encode_header(header, command, request_id, payload_size, status);
	ret = write_all(fd, header, sizeof(header));
	if (!ret && payload_size)
		ret = write_all(fd, payload, payload_size);
	return ret;
}

static int recv_request(int fd, uint16_t *command, uint32_t *request_id,
			uint8_t *payload, uint32_t *payload_size)
{
	uint8_t header[MEMBRIDGE_HEADER_SIZE];
	uint32_t size;
	int ret;

	ret = read_exact(fd, header, sizeof(header));
	if (ret != 1)
		return ret;
	if (membridge_load_be32(header) != MEMBRIDGE_MAGIC ||
	    membridge_load_be16(header + 4) != MEMBRIDGE_PROTOCOL_VERSION ||
	    membridge_load_be32(header + 16) != 0)
		return -EPROTO;

	size = membridge_load_be32(header + 12);
	if (size > MEMBRIDGE_MAX_PAYLOAD)
		return -EMSGSIZE;
	*command = membridge_load_be16(header + 6);
	*request_id = membridge_load_be32(header + 8);
	*payload_size = size;
	if (!size)
		return 1;
	return read_exact(fd, payload, size);
}

static int configure_client_socket(int fd, int tcp_socket)
{
	const int enabled = 1;
	struct timeval timeout = {
		.tv_sec = MEMBRIDGE_IDLE_TIMEOUT_SEC,
		.tv_usec = 0,
	};

	if ((tcp_socket && setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled,
				    sizeof(enabled)) < 0) ||
	    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
		       sizeof(timeout)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
		       sizeof(timeout)) < 0)
		return -errno;
	return 0;
}

static int create_tcp_listener(uint16_t port)
{
	const int enabled = 1;
	struct sockaddr_in address;
	int fd;

	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled,
		       sizeof(enabled)) < 0) {
		int ret = -errno;
		close(fd);
		return ret;
	}

	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	address.sin_port = htons(port);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    listen(fd, 4) < 0) {
		int ret = -errno;
		close(fd);
		return ret;
	}
	return fd;
}

static int validate_unix_parent(const char *path)
{
	char parent[sizeof(((struct sockaddr_un *)0)->sun_path)];
	const char *separator = strrchr(path, '/');
	struct stat st;
	size_t length;

	if (!separator || separator == path)
		return -EINVAL;
	length = (size_t)(separator - path);
	if (length >= sizeof(parent))
		return -ENAMETOOLONG;
	memcpy(parent, path, length);
	parent[length] = '\0';
	if (lstat(parent, &st) < 0)
		return -errno;
	if (!S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 022))
		return -EPERM;
	return 0;
}

static int create_unix_listener(const char *path, uid_t proxy_uid)
{
	struct sockaddr_un address;
	size_t path_length = strlen(path);
	int fd;
	int ret;

	if (!path_length || path_length >= sizeof(address.sun_path))
		return -ENAMETOOLONG;
	ret = validate_unix_parent(path);
	if (ret)
		return ret;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	memcpy(address.sun_path, path, path_length + 1);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    chown(path, proxy_uid, proxy_uid) < 0 || chmod(path, 0600) < 0 ||
	    listen(fd, 4) < 0) {
		ret = -errno;
		close(fd);
		unlink(path);
		return ret;
	}
	return fd;
}

static int validate_unix_peer(int fd, uid_t proxy_uid)
{
	struct ucred credentials;
	socklen_t size = sizeof(credentials);

	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) < 0)
		return -errno;
	if (size != sizeof(credentials) || credentials.uid != proxy_uid)
		return -EACCES;
	return 0;
}

static int drop_gateway_privileges(uid_t uid, pid_t worker_pid)
{
	struct rlimit limit;

	if (prctl(PR_SET_PDEATHSIG, SIGTERM, 0, 0, 0) < 0)
		return -errno;
	limit.rlim_cur = 0;
	limit.rlim_max = 0;
	if (setrlimit(RLIMIT_CORE, &limit) < 0)
		return -errno;
	limit.rlim_cur = 64;
	limit.rlim_max = 64;
	if (setrlimit(RLIMIT_NOFILE, &limit) < 0)
		return -errno;
	if (setgroups(0, NULL) < 0 || setgid(uid) < 0 || setuid(uid) < 0)
		return -errno;
	if (prctl(PR_SET_PDEATHSIG, SIGTERM, 0, 0, 0) < 0 ||
	    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
	    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
		return -errno;
	if (getppid() != worker_pid)
		return -ECHILD;
	if (getuid() != uid || geteuid() != uid || getgid() != uid ||
	    getegid() != uid)
		return -EPERM;
	return 0;
}

static int harden_root_worker(void)
{
	struct rlimit limit = {
		.rlim_cur = 0,
		.rlim_max = 0,
	};

	if (setrlimit(RLIMIT_CORE, &limit) < 0 ||
	    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
		return -errno;
	return 0;
}

static int send_startup_status(int fd, int32_t status)
{
	uint8_t packet[INTERNAL_STATUS_SIZE];

	membridge_store_be32(packet, (uint32_t)status);
	return write_all(fd, packet, sizeof(packet));
}

static int receive_startup_status(int fd)
{
	struct pollfd event = {
		.fd = fd,
		.events = POLLIN,
	};
	uint8_t packet[INTERNAL_STATUS_SIZE];
	int32_t status;
	ssize_t nr;
	int ret;

	interrupt_fd = fd;
	if (stop_requested) {
		ret = -EINTR;
		goto out;
	}
	do {
		ret = poll(&event, 1, MEMBRIDGE_STARTUP_TIMEOUT_MS);
	} while (ret < 0 && errno == EINTR && !stop_requested);
	if (stop_requested) {
		ret = -EINTR;
		goto out;
	}
	if (ret < 0) {
		ret = -errno;
		goto out;
	}
	if (!ret) {
		ret = -ETIMEDOUT;
		goto out;
	}
	if (!(event.revents & (POLLIN | POLLHUP))) {
		ret = -EIO;
		goto out;
	}
	nr = recv(fd, packet, sizeof(packet), 0);
	if (nr != (ssize_t)sizeof(packet)) {
		ret = nr < 0 ? -errno : nr ? -EPROTO : -ECONNRESET;
		goto out;
	}
	status = (int32_t)membridge_load_be32(packet);
	ret = status > 0 ? -EPROTO : status;
out:
	interrupt_fd = -1;
	return ret;
}

static int reap_gateway(pid_t pid)
{
	const struct timespec delay = {
		.tv_sec = 0,
		.tv_nsec = MEMBRIDGE_CHILD_POLL_NS,
	};
	unsigned int attempts = MEMBRIDGE_CHILD_GRACE_POLLS;
	int phase;

	for (phase = 0; phase < 2; phase++) {
		unsigned int i;

		for (i = 0; i < attempts; i++) {
			pid_t waited = waitpid(pid, NULL, WNOHANG);

			if (waited == pid)
				return 0;
			if (waited < 0 && errno != EINTR)
				return -errno;
			(void)nanosleep(&delay, NULL);
		}
		if (kill(pid, SIGKILL) < 0 && errno != ESRCH)
			return -errno;
		attempts = MEMBRIDGE_CHILD_KILL_POLLS;
	}
	return -ETIMEDOUT;
}

static int validate_batch_request(const uint8_t *payload, size_t size,
				  uint16_t *count)
{
	uint16_t nr;
	size_t expected;
	uint16_t i;

	if (size < BATCH_REQUEST_BASE_SIZE)
		return -EINVAL;
	nr = membridge_load_be16(payload + 4);
	if (!membridge_load_be32(payload) ||
	    membridge_load_be32(payload) > INT32_MAX || !nr ||
	    nr > MEMBRIDGE_MAX_BATCH ||
	    membridge_load_be16(payload + 6))
		return -EINVAL;
	expected = BATCH_REQUEST_BASE_SIZE + (size_t)nr * BATCH_REQUEST_ITEM_SIZE;
	if (size != expected)
		return -EINVAL;
	for (i = 0; i < nr; i++) {
		const uint8_t *item = payload + BATCH_REQUEST_BASE_SIZE +
				      (size_t)i * BATCH_REQUEST_ITEM_SIZE;
		uint16_t read_size = membridge_load_be16(item + 8);

		if (!read_size || read_size > MEMBRIDGE_MAX_READ_SIZE ||
		    membridge_load_be16(item + 10))
			return -EINVAL;
	}
	*count = nr;
	return 0;
}

static int build_batch_response(int mem_fd, const uint8_t *payload,
				size_t payload_size, uint8_t *response,
				size_t *response_size,
				struct batch_read_req *req)
{
	uint16_t count;
	size_t used = BATCH_RESPONSE_BASE_SIZE;
	uint16_t i;
	int ret;

	ret = validate_batch_request(payload, payload_size, &count);
	if (ret)
		return ret;
	memset(req, 0, sizeof(*req));
	req->pid = (int32_t)membridge_load_be32(payload);
	req->count = count;
	for (i = 0; i < count; i++) {
		const uint8_t *item = payload + BATCH_REQUEST_BASE_SIZE +
				      (size_t)i * BATCH_REQUEST_ITEM_SIZE;

		req->addrs[i] = membridge_load_be64(item);
		req->sizes[i] = membridge_load_be16(item + 8);
	}

	if (ioctl(mem_fd, IOCTL_BATCH_READ, req) < 0)
		return -errno;
	membridge_store_be16(response, count);
	membridge_store_be16(response + 2, 0);
	for (i = 0; i < count; i++) {
		int32_t status = req->status[i];
		uint16_t data_size = 0;
		uint8_t *item = response + used;

		if (status >= 0) {
			if ((uint32_t)status > req->sizes[i] ||
			    (uint32_t)status > MEMBRIDGE_MAX_READ_SIZE)
				status = -EIO;
			else
				data_size = (uint16_t)status;
		}
		membridge_store_be32(item, (uint32_t)status);
		membridge_store_be16(item + 4, data_size);
		membridge_store_be16(item + 6, 0);
		used += BATCH_RESPONSE_ITEM_SIZE;
		if (data_size) {
			memcpy(response + used,
			       &req->data[(size_t)i * MEM_RW_BATCH_DATA_SIZE],
			       data_size);
			used += data_size;
		}
	}
	*response_size = used;
	return 0;
}

static int begin_mem_session(int mem_fd, struct mem_rw_session_req *session)
{
	memset(session, 0, sizeof(*session));
	session->version = MEM_RW_SESSION_ABI_VERSION;
	session->lease_ms = MEMBRIDGE_SESSION_LEASE_MS;
	if (ioctl(mem_fd, MEM_RW_BEGIN_SESSION, session) < 0)
		return -errno;
	if (session->version != MEM_RW_SESSION_ABI_VERSION ||
	    session->lease_ms < MEM_RW_SESSION_MIN_LEASE_MS ||
	    session->lease_ms > MEM_RW_SESSION_MAX_LEASE_MS ||
	    !session->session_id || !session->expires_at_boottime_ns ||
	    session->flags || session->reserved[0] || session->reserved[1])
		return -EPROTO;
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
	wipe_bytes(&session, sizeof(session));
	return ret;
}

static int detect_session_gate(int mem_fd, int required, int *supported)
{
	struct mem_rw_session_req session;
	int revoke_ret;
	int ret;

	ret = begin_mem_session(mem_fd, &session);
	if (ret == -ENOTTY || ret == -EOPNOTSUPP) {
		wipe_bytes(&session, sizeof(session));
		*supported = 0;
		return required ? -EOPNOTSUPP : 0;
	}
	if (ret) {
		wipe_bytes(&session, sizeof(session));
		return ret;
	}
	revoke_ret = revoke_mem_session(mem_fd, session.session_id);
	wipe_bytes(&session, sizeof(session));
	if (revoke_ret)
		return revoke_ret;
	*supported = 1;
	return 0;
}

static int run_batch_read(int mem_fd, int session_gate,
			  const uint8_t *request, size_t request_size,
			  uint8_t *response, size_t *response_size,
			  struct batch_read_req *batch)
{
	struct mem_rw_session_req session;
	int revoke_ret = 0;
	int ret;

	if (session_gate) {
		ret = begin_mem_session(mem_fd, &session);
		if (ret)
			return ret;
	}
	ret = build_batch_response(mem_fd, request, request_size, response,
				   response_size, batch);
	if (session_gate) {
		revoke_ret = revoke_mem_session(mem_fd, session.session_id);
		wipe_bytes(&session, sizeof(session));
	}
	return ret ? ret : revoke_ret;
}

static int worker_loop(int control_fd, int mem_fd, int session_gate)
{
	uint8_t request[BATCH_REQUEST_MAX_SIZE];
	uint8_t response[INTERNAL_STATUS_SIZE + BATCH_RESPONSE_MAX_SIZE];
	struct batch_read_req *batch;
	int result = 0;

	batch = calloc(1, sizeof(*batch));
	if (!batch)
		return -ENOMEM;
	interrupt_fd = control_fd;
	while (!stop_requested) {
		size_t response_size = 0;
		ssize_t nr;
		int ret;

		nr = recv(control_fd, request, sizeof(request), 0);
		if (nr < 0) {
			if (errno == EINTR)
				continue;
			if (!stop_requested)
				result = -errno;
			break;
		}
		if (!nr)
			break;
		ret = run_batch_read(mem_fd, session_gate, request, (size_t)nr,
				     response + INTERNAL_STATUS_SIZE,
				     &response_size, batch);
		membridge_store_be32(response, (uint32_t)ret);
		if (ret)
			response_size = 0;
		nr = send(control_fd, response,
			  INTERNAL_STATUS_SIZE + response_size, MSG_NOSIGNAL);
		if (nr != (ssize_t)(INTERNAL_STATUS_SIZE + response_size)) {
			if (nr < 0 && !stop_requested)
				result = -errno;
			else if (!stop_requested)
				result = -EIO;
			break;
		}
	}
	interrupt_fd = -1;
	wipe_bytes(batch, sizeof(*batch));
	free(batch);
	return result;
}

static int request_worker(int worker_fd, const uint8_t *request,
			  size_t request_size, uint8_t *response,
			  uint32_t *response_size)
{
	uint8_t packet[INTERNAL_STATUS_SIZE + BATCH_RESPONSE_MAX_SIZE];
	ssize_t nr;
	int32_t status;

	nr = send(worker_fd, request, request_size, MSG_NOSIGNAL);
	if (nr != (ssize_t)request_size)
		return nr < 0 ? -errno : -EIO;
	nr = recv(worker_fd, packet, sizeof(packet), 0);
	if (nr < (ssize_t)INTERNAL_STATUS_SIZE)
		return nr < 0 ? -errno : -EIO;
	status = (int32_t)membridge_load_be32(packet);
	if (status)
		return status;
	*response_size = (uint32_t)nr - INTERNAL_STATUS_SIZE;
	memcpy(response, packet + INTERNAL_STATUS_SIZE, *response_size);
	return 0;
}

static int handle_client(int client_fd, int worker_fd,
			 const uint8_t token[MEMBRIDGE_TOKEN_SIZE],
			 uint16_t port, uint32_t capabilities)
{
	uint8_t *payload;
	uint8_t *response;
	int authenticated = 0;
	int result = 0;

	payload = calloc(1, MEMBRIDGE_MAX_PAYLOAD);
	response = calloc(1, MEMBRIDGE_MAX_PAYLOAD);
	if (!payload || !response) {
		result = -ENOMEM;
		goto out;
	}

	while (!stop_requested) {
		uint32_t payload_size = 0;
		uint32_t request_id = 0;
		uint32_t response_size = 0;
		uint16_t command = 0;
		int32_t status = 0;
		int ret;

		ret = recv_request(client_fd, &command, &request_id, payload,
				   &payload_size);
		if (ret == 0)
			break;
		if (ret < 0) {
			result = ret;
			break;
		}

		if (!authenticated) {
			if (command != MEMBRIDGE_CMD_AUTH ||
			    payload_size != MEMBRIDGE_TOKEN_SIZE ||
			    !constant_time_equal(payload, token,
						 MEMBRIDGE_TOKEN_SIZE)) {
				(void)send_response(client_fd, command, request_id,
						    -EACCES, NULL, 0);
				result = -EACCES;
				break;
			}
			authenticated = 1;
			ret = send_response(client_fd, command, request_id, 0,
					    NULL, 0);
			if (ret) {
				result = ret;
				break;
			}
			continue;
		}

		switch (command) {
		case MEMBRIDGE_CMD_AUTH:
			status = -EALREADY;
			break;
		case MEMBRIDGE_CMD_PING:
			if (payload_size > 64)
				status = -EMSGSIZE;
			else {
				memcpy(response, payload, payload_size);
				response_size = payload_size;
			}
			break;
		case MEMBRIDGE_CMD_INFO:
			if (payload_size) {
				status = -EINVAL;
				break;
			}
			membridge_store_be16(response, 1);
			membridge_store_be16(response + 2,
					     MEMBRIDGE_PROTOCOL_VERSION);
			membridge_store_be32(response + 4, capabilities);
			membridge_store_be16(response + 8, MEMBRIDGE_MAX_BATCH);
			membridge_store_be16(response + 10,
					     MEMBRIDGE_MAX_READ_SIZE);
			membridge_store_be16(response + 12, port);
			membridge_store_be16(response + 14, 0);
			response_size = 16;
			break;
		case MEMBRIDGE_CMD_BATCH_READ:
			status = request_worker(worker_fd, payload, payload_size,
						response, &response_size);
			break;
		default:
			status = -EOPNOTSUPP;
			break;
		}

		ret = send_response(client_fd, command, request_id, status,
				    response_size ? response : NULL, response_size);
		if (ret) {
			result = ret;
			break;
		}
	}
out:
	if (payload) {
		wipe_bytes(payload, MEMBRIDGE_MAX_PAYLOAD);
		free(payload);
	}
	if (response) {
		wipe_bytes(response, MEMBRIDGE_MAX_PAYLOAD);
		free(response);
	}
	return result;
}

static int gateway_loop(int listen_fd, int worker_fd,
			const uint8_t token[MEMBRIDGE_TOKEN_SIZE], uint16_t port,
			uint32_t capabilities, int unix_listener,
			uid_t proxy_uid)
{
	int result = 0;

	interrupt_fd = listen_fd;
	while (!stop_requested) {
		int client_fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);

		if (client_fd < 0) {
			if (errno == EINTR)
				continue;
			if (!stop_requested)
				result = -errno;
			break;
		}
		interrupt_fd = client_fd;
		if ((!unix_listener || !validate_unix_peer(client_fd, proxy_uid)) &&
		    !configure_client_socket(client_fd, !unix_listener))
			(void)handle_client(client_fd, worker_fd, token, port,
					    capabilities);
		close(client_fd);
		interrupt_fd = stop_requested ? -1 : listen_fd;
	}
	interrupt_fd = -1;
	return result;
}

static int parse_u16(const char *text, uint16_t *value)
{
	char *end;
	unsigned long parsed;

	errno = 0;
	parsed = strtoul(text, &end, 10);
	if (errno || end == text || *end || !parsed || parsed > UINT16_MAX)
		return -1;
	*value = (uint16_t)parsed;
	return 0;
}

static int parse_uid(const char *text, uid_t *value)
{
	char *end;
	unsigned long parsed;

	errno = 0;
	parsed = strtoul(text, &end, 10);
	if (errno || end == text || *end || !parsed || parsed > UINT_MAX)
		return -1;
	*value = (uid_t)parsed;
	return 0;
}

static void usage(const char *program)
{
	fprintf(stderr,
		"Usage: %s [--port PORT] [--token-file PATH] "
		"[--gateway-uid UID] [--unix-socket PATH] [--proxy-uid UID] "
		"[--require-session-gate] [--require-token-file]\n"
		"This build listens only on loopback TCP or a protected Unix socket.\n",
		program);
}

int main(int argc, char **argv)
{
	const char *token_path = MEMBRIDGE_DEFAULT_TOKEN;
	const char *unix_socket_path = NULL;
	uint8_t token[MEMBRIDGE_TOKEN_SIZE] = { 0 };
	uid_t gateway_uid = MEMBRIDGE_DEFAULT_UID;
	uid_t proxy_uid = MEMBRIDGE_DEFAULT_UID;
	uint16_t port = MEMBRIDGE_DEFAULT_PORT;
	uint16_t advertised_port;
	uint32_t capabilities = MEMBRIDGE_CAP_BATCH_IOCTL |
				MEMBRIDGE_CAP_LOCAL_ONLY |
				MEMBRIDGE_CAP_PRIVILEGE_SPLIT;
	pid_t gateway_pid;
	pid_t worker_pid;
	int channels[2];
	int listen_fd;
	int mem_fd;
	int require_session_gate = 0;
	int require_token_file = 0;
	int session_gate = 0;
	int port_was_set = 0;
	int reap_result;
	int result;
	int i;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--port") && i + 1 < argc) {
			port_was_set = 1;
			if (parse_u16(argv[++i], &port)) {
				usage(argv[0]);
				return 2;
			}
		} else if (!strcmp(argv[i], "--token-file") && i + 1 < argc) {
			token_path = argv[++i];
		} else if (!strcmp(argv[i], "--gateway-uid") && i + 1 < argc) {
			if (parse_uid(argv[++i], &gateway_uid)) {
				usage(argv[0]);
				return 2;
			}
		} else if (!strcmp(argv[i], "--require-session-gate")) {
			require_session_gate = 1;
		} else if (!strcmp(argv[i], "--require-token-file")) {
			require_token_file = 1;
		} else if (!strcmp(argv[i], "--unix-socket") && i + 1 < argc) {
			unix_socket_path = argv[++i];
		} else if (!strcmp(argv[i], "--proxy-uid") && i + 1 < argc) {
			if (parse_uid(argv[++i], &proxy_uid)) {
				usage(argv[0]);
				return 2;
			}
		} else {
			usage(argv[0]);
			return 2;
		}
	}
	if (unix_socket_path && port_was_set) {
		usage(argv[0]);
		return 2;
	}
	if (unix_socket_path && !require_token_file) {
		fprintf(stderr,
			"membridge: Unix upstream requires --require-token-file\n");
		return 2;
	}

	umask(077);
	if (install_signal_handlers()) {
		perror("sigaction");
		return 1;
	}
	result = harden_root_worker();
	if (result) {
		errno = -result;
		perror("harden root worker");
		return 1;
	}
	result = load_token(token_path, token, require_token_file);
	if (result) {
		errno = -result;
		perror("load token");
		return 1;
	}
	mem_fd = open(MEM_RW_DEV_PATH, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (mem_fd < 0) {
		perror("open(" MEM_RW_DEV_PATH ")");
		wipe_bytes(token, sizeof(token));
		return 1;
	}
	result = detect_session_gate(mem_fd, require_session_gate,
				     &session_gate);
	if (result) {
		errno = -result;
		perror("mem_rw session gate");
		close(mem_fd);
		wipe_bytes(token, sizeof(token));
		return 1;
	}
	if (session_gate)
		capabilities |= MEMBRIDGE_CAP_SESSION_GATE;
	if (unix_socket_path) {
		listen_fd = create_unix_listener(unix_socket_path, proxy_uid);
		advertised_port = 0;
		capabilities |= MEMBRIDGE_CAP_UNIX_UPSTREAM;
	} else {
		listen_fd = create_tcp_listener(port);
		advertised_port = port;
	}
	if (listen_fd < 0) {
		errno = -listen_fd;
		perror(unix_socket_path ? "listen(unix)" : "listen(127.0.0.1)");
		close(mem_fd);
		wipe_bytes(token, sizeof(token));
		return 1;
	}
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, channels) < 0) {
		perror("socketpair");
		close(listen_fd);
		if (unix_socket_path)
			unlink(unix_socket_path);
		close(mem_fd);
		wipe_bytes(token, sizeof(token));
		return 1;
	}

	worker_pid = getpid();
	gateway_pid = fork();
	if (gateway_pid < 0) {
		perror("fork");
		close(channels[0]);
		close(channels[1]);
		close(listen_fd);
		if (unix_socket_path)
			unlink(unix_socket_path);
		close(mem_fd);
		wipe_bytes(token, sizeof(token));
		return 1;
	}
	if (!gateway_pid) {
		close(channels[0]);
		close(mem_fd);
		result = drop_gateway_privileges(gateway_uid, worker_pid);
		if (result) {
			int startup_error = result;

			errno = -result;
			perror("drop gateway privileges");
			(void)send_startup_status(channels[1], startup_error);
			result = startup_error;
		} else {
			result = stop_requested ? -EINTR :
				 send_startup_status(channels[1], 0);
			if (!result) {
				if (unix_socket_path)
					fprintf(stderr,
						"membridge: local gateway on %s "
						"as uid %u\n",
						unix_socket_path,
						(unsigned int)gateway_uid);
				else
					fprintf(stderr,
						"membridge: local gateway on "
						"127.0.0.1:%u as uid %u\n",
						port, (unsigned int)gateway_uid);
				result = gateway_loop(listen_fd, channels[1], token,
						      advertised_port, capabilities,
						      unix_socket_path != NULL, proxy_uid);
			}
		}
		close(channels[1]);
		close(listen_fd);
		wipe_bytes(token, sizeof(token));
		return result ? 1 : 0;
	}

	close(channels[1]);
	close(listen_fd);
	wipe_bytes(token, sizeof(token));
	result = receive_startup_status(channels[0]);
	if (!result && stop_requested)
		result = -EINTR;
	if (result) {
		close(channels[0]);
		close(mem_fd);
		if (unix_socket_path)
			unlink(unix_socket_path);
		kill(gateway_pid, SIGTERM);
		reap_result = reap_gateway(gateway_pid);
		if (reap_result && !stop_requested) {
			errno = -reap_result;
			perror("reap gateway");
		}
		if (!stop_requested) {
			errno = -result;
			perror("gateway startup");
		}
		return stop_requested ? 0 : 1;
	}
	fprintf(stderr,
		"membridge: root worker ready (gateway pid %d, session gate %s)\n",
		(int)gateway_pid, session_gate ? "on" : "off");
	result = worker_loop(channels[0], mem_fd, session_gate);
	close(channels[0]);
	close(mem_fd);
	if (kill(gateway_pid, SIGTERM) < 0 && errno != ESRCH && !result)
		result = -errno;
	reap_result = reap_gateway(gateway_pid);
	if (reap_result && !result)
		result = reap_result;
	else if (!stop_requested && !result)
		result = -ECHILD;
	if (unix_socket_path && unlink(unix_socket_path) < 0 &&
	    errno != ENOENT && !result)
		result = -errno;
	if (result && !stop_requested) {
		errno = -result;
		perror("membridge worker");
	}
	return result && !stop_requested ? 1 : 0;
}
