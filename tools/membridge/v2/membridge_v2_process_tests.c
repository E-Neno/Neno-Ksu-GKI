// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include "membridge_v2_common.h"

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef MEMBRIDGE_V2_TESTING
#error "process tests must be built with MEMBRIDGE_V2_TESTING"
#endif

#define TEST_WAIT_POLLS 1000U
#define TEST_WAIT_NS    10000000L

struct process_test_config {
	const char *gateway_path;
	const char *runtime_dir;
	const char *worker_path;
	uid_t gateway_uid;
	uid_t proxy_uid;
};

struct gateway_process {
	pid_t pid;
	int control_fd;
};

enum gateway_fd_fixture {
	GATEWAY_FDS_CLEAN,
	GATEWAY_FD_EXTRA,
	GATEWAY_STDOUT_BAD_DEVICE,
};

static unsigned int failures;

static int path_is_under_trusted_root(const char *path)
{
	const size_t root_size = strlen(MEMBRIDGE_V2_TRUSTED_ROOT);

	return path && !strncmp(path, MEMBRIDGE_V2_TRUSTED_ROOT, root_size) &&
	       path[root_size] == '/' && path[root_size + 1];
}

static void check_result(int condition, const char *name)
{
	if (condition)
		return;
	fprintf(stderr, "FAIL: %s\n", name);
	failures++;
}

static void usage(const char *program)
{
	fprintf(stderr,
		"Usage: %s --worker PATH --gateway PATH --runtime-dir PATH "
		"--gateway-uid UID --proxy-uid UID\n",
		program);
}

static int parse_arguments(int argc, char **argv,
			   struct process_test_config *config)
{
	int index;

	memset(config, 0, sizeof(*config));
	for (index = 1; index < argc; index++) {
		if (!strcmp(argv[index], "--worker") && index + 1 < argc) {
			config->worker_path = argv[++index];
		} else if (!strcmp(argv[index], "--gateway") &&
			   index + 1 < argc) {
			config->gateway_path = argv[++index];
		} else if (!strcmp(argv[index], "--runtime-dir") &&
			   index + 1 < argc) {
			config->runtime_dir = argv[++index];
		} else if (!strcmp(argv[index], "--gateway-uid") &&
			   index + 1 < argc) {
			if (membridge_v2_parse_uid(argv[++index],
						   &config->gateway_uid))
				return -1;
		} else if (!strcmp(argv[index], "--proxy-uid") &&
			   index + 1 < argc) {
			if (membridge_v2_parse_uid(argv[++index], &config->proxy_uid))
				return -1;
		} else {
			return -1;
		}
	}
	if (!path_is_under_trusted_root(config->worker_path) ||
	    !path_is_under_trusted_root(config->gateway_path) ||
	    !path_is_under_trusted_root(config->runtime_dir) ||
	    !config->gateway_uid || !config->proxy_uid ||
	    config->gateway_uid == config->proxy_uid)
		return -1;
	return 0;
}

static int validate_runtime_directory(const char *path)
{
	struct stat status;

	if (lstat(path, &status) < 0)
		return -errno;
	if (!S_ISDIR(status.st_mode) || status.st_uid != 0 ||
	    (status.st_mode & 022) || !(status.st_mode & 0001))
		return -EPERM;
	return 0;
}

static int build_runtime_path(char *buffer, size_t capacity,
			      const char *directory, const char *name)
{
	int written = snprintf(buffer, capacity, "%s/%s", directory, name);

	if (written < 0 || written >= (int)capacity)
		return -ENAMETOOLONG;
	return 0;
}

static int remove_test_path(const char *path)
{
	struct stat status;

	if (unlink(path) < 0 && errno != ENOENT)
		return -errno;
	if (lstat(path, &status) == 0)
		return -EEXIST;
	return errno == ENOENT ? 0 : -errno;
}

static int open_gateway_test_executable(const char *path)
{
	struct stat status;
	int fd;
	int ret;

	fd = open(path, O_PATH | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &status) < 0) {
		ret = -errno;
		close(fd);
		return ret;
	}
	if (!S_ISREG(status.st_mode) || status.st_uid != 0 ||
	    (status.st_mode & 022) || !(status.st_mode & 0111)) {
		close(fd);
		return -EPERM;
	}
	return fd;
}

static void exec_gateway_child(const struct process_test_config *config,
			       int control_fd, pid_t worker_pid,
			       const char *socket_path,
			       enum gateway_fd_fixture fixture)
{
	char control_text[32];
	char pid_text[32];
	char uid_text[32];
	char *arguments[11];
	char *environment[] = { NULL };
	int executable_fd;

	if (membridge_v2_prepare_gateway_exec_fds(control_fd))
		_exit(126);
	if (fixture == GATEWAY_STDOUT_BAD_DEVICE) {
		int bad_fd = open("/dev/zero", O_RDWR | O_CLOEXEC | O_NOFOLLOW);

		if (bad_fd < 0 || dup3(bad_fd, STDOUT_FILENO, 0) < 0)
			_exit(126);
		close(bad_fd);
	}
	if (fixture == GATEWAY_FD_EXTRA) {
		int extra_fd = open("/dev/zero", O_RDONLY | O_NOFOLLOW);

		if (extra_fd <= MEMBRIDGE_V2_GATEWAY_CONTROL_FD)
			_exit(126);
	}
	if (snprintf(control_text, sizeof(control_text), "%d",
		     MEMBRIDGE_V2_GATEWAY_CONTROL_FD) >= (int)sizeof(control_text) ||
	    snprintf(pid_text, sizeof(pid_text), "%d", (int)worker_pid) >=
		    (int)sizeof(pid_text) ||
	    snprintf(uid_text, sizeof(uid_text), "%u",
		     (unsigned int)config->gateway_uid) >= (int)sizeof(uid_text))
		_exit(126);
	arguments[0] = (char *)"membridge_gateway_test";
	arguments[1] = (char *)"--control-fd";
	arguments[2] = control_text;
	arguments[3] = (char *)"--worker-pid";
	arguments[4] = pid_text;
	arguments[5] = (char *)"--gateway-uid";
	arguments[6] = uid_text;
	arguments[7] = (char *)"--unix-socket";
	arguments[8] = (char *)socket_path;
	arguments[9] = (char *)"--test-allow-unconfined";
	arguments[10] = NULL;
	executable_fd = open_gateway_test_executable(config->gateway_path);
	if (executable_fd < 0)
		_exit(126);
	(void)syscall(SYS_execveat, executable_fd, "", arguments, environment,
		      AT_EMPTY_PATH);
	_exit(126);
}

static int start_gateway(const struct process_test_config *config,
			 const char *socket_path,
			 enum gateway_fd_fixture fixture,
			 struct gateway_process *process)
{
	int channels[2];
	pid_t child;

	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, channels) < 0)
		return -errno;
	if (membridge_v2_enable_passcred(channels[0]) ||
	    membridge_v2_enable_passcred(channels[1])) {
		close(channels[0]);
		close(channels[1]);
		return -EIO;
	}
	child = fork();
	if (child < 0) {
		int ret = -errno;

		close(channels[0]);
		close(channels[1]);
		return ret;
	}
	if (!child) {
		close(channels[0]);
		exec_gateway_child(config, channels[1], getppid(),
				   socket_path, fixture);
	}
	close(channels[1]);
	process->pid = child;
	process->control_fd = channels[0];
	return 0;
}

static int stop_process(pid_t pid)
{
	const struct timespec delay = {
		.tv_sec = 0,
		.tv_nsec = TEST_WAIT_NS,
	};
	unsigned int index;

	if (kill(pid, SIGTERM) < 0 && errno != ESRCH)
		return -errno;
	for (index = 0; index < TEST_WAIT_POLLS; index++) {
		pid_t waited = waitpid(pid, NULL, WNOHANG);

		if (waited == pid || (waited < 0 && errno == ECHILD))
			return 0;
		if (waited < 0 && errno != EINTR)
			return -errno;
		(void)nanosleep(&delay, NULL);
	}
	if (kill(pid, SIGKILL) < 0 && errno != ESRCH)
		return -errno;
	return waitpid(pid, NULL, 0) == pid ? 0 : -errno;
}

static int receive_exec_ready(struct gateway_process *process,
			      uid_t expected_uid, int32_t *status)
{
	static const uint8_t zero_nonce[MEMBRIDGE_V2_NONCE_SIZE];

	return membridge_v2_receive_status(
		process->control_fd, MEMBRIDGE_V2_EXEC_READY,
		MEMBRIDGE_V2_STARTUP_TIMEOUT_MS, process->pid, expected_uid,
		expected_uid, zero_nonce, status);
}

static int create_test_listener(const char *path, uid_t proxy_uid)
{
	struct sockaddr_un address;
	int fd;
	int ret;

	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	memcpy(address.sun_path, path, strlen(path) + 1);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    chown(path, proxy_uid, proxy_uid) < 0 || chmod(path, 0600) < 0 ||
	    listen(fd, 1) < 0) {
		ret = -errno;
		close(fd);
		unlink(path);
		return ret;
	}
	return fd;
}

static void make_bootstrap(const struct process_test_config *config,
			   struct membridge_v2_bootstrap *bootstrap)
{
	size_t index;

	memset(bootstrap, 0, sizeof(*bootstrap));
	bootstrap->worker_pid = getpid();
	bootstrap->gateway_uid = config->gateway_uid;
	bootstrap->proxy_uid = config->proxy_uid;
	bootstrap->flags = MEMBRIDGE_V2_FLAG_UNIX_LISTENER;
	bootstrap->capabilities = MEMBRIDGE_V2_REQUIRED_CAPABILITIES;
	for (index = 0; index < sizeof(bootstrap->nonce); index++)
		bootstrap->nonce[index] = (uint8_t)(index + 1);
	for (index = 0; index < sizeof(bootstrap->token); index++)
		bootstrap->token[index] = (uint8_t)(index + 0x40U);
}

static void encode_mbr_request(uint8_t header[MEMBRIDGE_HEADER_SIZE],
			       uint16_t command, uint32_t request_id,
			       uint32_t payload_size)
{
	membridge_store_be32(header, MEMBRIDGE_MAGIC);
	membridge_store_be16(header + 4, MEMBRIDGE_PROTOCOL_VERSION);
	membridge_store_be16(header + 6, command);
	membridge_store_be32(header + 8, request_id);
	membridge_store_be32(header + 12, payload_size);
	membridge_store_be32(header + 16, 0);
}

static int proxy_info_id_zero_child(
	const char *socket_path, uid_t proxy_uid,
	const struct membridge_v2_bootstrap *bootstrap)
{
	const int stdio_fds[] = { STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO };
	struct sockaddr_un address;
	struct timeval timeout = {
		.tv_sec = 2,
		.tv_usec = 0,
	};
	uint8_t header[MEMBRIDGE_HEADER_SIZE];
	uint8_t info[16];
	int fd;
	int ret;

	ret = membridge_v2_close_fds_except(
		stdio_fds, sizeof(stdio_fds) / sizeof(stdio_fds[0]));
	if (ret)
		return ret;
	if (setgroups(0, NULL) < 0 ||
	    setresgid(proxy_uid, proxy_uid, proxy_uid) < 0 ||
	    setresuid(proxy_uid, proxy_uid, proxy_uid) < 0)
		return -errno;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
		       sizeof(timeout)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
		       sizeof(timeout)) < 0) {
		ret = -errno;
		goto out;
	}
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	memcpy(address.sun_path, socket_path, strlen(socket_path) + 1);
	if (connect(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
		ret = -errno;
		goto out;
	}
	encode_mbr_request(header, MEMBRIDGE_CMD_AUTH, 1,
			   MEMBRIDGE_TOKEN_SIZE);
	ret = membridge_v2_write_stream(fd, header, sizeof(header));
	if (!ret)
		ret = membridge_v2_write_stream(
			fd, bootstrap->token, MEMBRIDGE_TOKEN_SIZE);
	if (ret)
		goto out;
	ret = membridge_v2_read_stream_exact(fd, header, sizeof(header));
	if (ret != 1 || membridge_load_be32(header) != MEMBRIDGE_MAGIC ||
	    membridge_load_be16(header + 4) != MEMBRIDGE_PROTOCOL_VERSION ||
	    membridge_load_be16(header + 6) != MEMBRIDGE_CMD_AUTH ||
	    membridge_load_be32(header + 8) != 1 ||
	    membridge_load_be32(header + 12) != 0 ||
	    membridge_load_be32(header + 16) != 0) {
		ret = -EPROTO;
		goto out;
	}
	encode_mbr_request(header, MEMBRIDGE_CMD_INFO, 0, 0);
	ret = membridge_v2_write_stream(fd, header, sizeof(header));
	if (ret)
		goto out;
	ret = membridge_v2_read_stream_exact(fd, header, sizeof(header));
	if (ret != 1 || membridge_load_be32(header) != MEMBRIDGE_MAGIC ||
	    membridge_load_be16(header + 4) != MEMBRIDGE_PROTOCOL_VERSION ||
	    membridge_load_be16(header + 6) != MEMBRIDGE_CMD_INFO ||
	    membridge_load_be32(header + 8) != 0 ||
	    membridge_load_be32(header + 12) != sizeof(info) ||
	    membridge_load_be32(header + 16) != 0) {
		ret = -EPROTO;
		goto out;
	}
	ret = membridge_v2_read_stream_exact(fd, info, sizeof(info));
	if (ret != 1 ||
	    membridge_load_be16(info + 2) != MEMBRIDGE_PROTOCOL_VERSION ||
	    membridge_load_be32(info + 4) !=
			 MEMBRIDGE_V2_REQUIRED_CAPABILITIES ||
	    membridge_load_be16(info + 12) != 0 ||
	    membridge_load_be16(info + 14) != 0)
		ret = -EPROTO;
	else
		ret = 0;
out:
	membridge_v2_wipe(header, sizeof(header));
	membridge_v2_wipe(info, sizeof(info));
	close(fd);
	return ret;
}

static int test_proxy_info_id_zero(
	const char *socket_path, uid_t proxy_uid,
	const struct membridge_v2_bootstrap *bootstrap)
{
	pid_t child = fork();
	int status;

	if (child < 0)
		return -errno;
	if (!child)
		_exit(proxy_info_id_zero_child(
			socket_path, proxy_uid, bootstrap) ? 1 : 0);
	if (waitpid(child, &status, 0) != child)
		return -errno;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -EPROTO;
}

static void test_gateway_fd_leak(const struct process_test_config *config,
				 const char *socket_path)
{
	struct gateway_process process = { .pid = -1, .control_fd = -1 };
	int32_t status = 0;
	int ret;

	ret = start_gateway(config, socket_path, GATEWAY_FD_EXTRA, &process);
	check_result(ret == 0, "leaked fd gateway starts");
	if (ret)
		return;
	ret = receive_exec_ready(&process, config->gateway_uid, &status);
	check_result(ret == 0 && status == -EBUSY,
		     "gateway rejects inherited extra fd");
	close(process.control_fd);
	check_result(stop_process(process.pid) == 0,
		     "leaked fd gateway is reaped");
}

static void test_gateway_bad_stdio(const struct process_test_config *config,
				   const char *socket_path)
{
	struct gateway_process process = { .pid = -1, .control_fd = -1 };
	int32_t status = 0;
	int ret;

	ret = start_gateway(
		config, socket_path, GATEWAY_STDOUT_BAD_DEVICE, &process);
	check_result(ret == 0, "bad stdio gateway starts");
	if (ret)
		return;
	ret = receive_exec_ready(&process, config->gateway_uid, &status);
	check_result(ret == 0 && status == -EPERM,
		     "gateway rejects non-null stdout");
	close(process.control_fd);
	check_result(stop_process(process.pid) == 0,
		     "bad stdio gateway is reaped");
}

static void test_gateway_wrong_uid(const struct process_test_config *config,
				  const char *socket_path)
{
	struct gateway_process process = { .pid = -1, .control_fd = -1 };
	int32_t status = 0;
	int ret;

	ret = start_gateway(config, socket_path, GATEWAY_FDS_CLEAN, &process);
	check_result(ret == 0, "wrong uid gateway starts");
	if (ret)
		return;
	ret = receive_exec_ready(&process, config->proxy_uid, &status);
	check_result(ret == -EACCES,
		     "worker distinguishes wrong EXEC_READY credentials");
	close(process.control_fd);
	check_result(stop_process(process.pid) == 0,
		     "wrong uid gateway is reaped");
}

static void test_gateway_bootstrap(const struct process_test_config *config,
				   const char *socket_path,
				   int wrong_capabilities)
{
	struct membridge_v2_bootstrap bootstrap;
	struct gateway_process process = { .pid = -1, .control_fd = -1 };
	uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE];
	int listener_fd = -1;
	int32_t status = 0;
	int ret;

	ret = remove_test_path(socket_path);
	check_result(ret == 0, "bootstrap precondition socket is absent");
	if (ret)
		return;
	ret = start_gateway(config, socket_path, GATEWAY_FDS_CLEAN, &process);
	check_result(ret == 0, wrong_capabilities ?
		     "bad capability gateway starts" : "valid gateway starts");
	if (ret)
		return;
	ret = receive_exec_ready(&process, config->gateway_uid, &status);
	check_result(ret == 0 && status == 0, wrong_capabilities ?
		     "bad capability gateway reaches EXEC_READY" :
		     "valid gateway reaches EXEC_READY");
	if (ret || status)
		goto out;
	listener_fd = create_test_listener(socket_path, config->proxy_uid);
	check_result(listener_fd >= 0, "test Unix listener is created");
	if (listener_fd < 0)
		goto out;
	make_bootstrap(config, &bootstrap);
	if (wrong_capabilities)
		bootstrap.capabilities &= ~MEMBRIDGE_CAP_SESSION_GATE;
	membridge_v2_encode_bootstrap(packet, &bootstrap);
	ret = membridge_v2_send_packet_with_fd(
		process.control_fd, packet, sizeof(packet), listener_fd);
	check_result(ret == 0, "bootstrap and listener fd send");
	if (wrong_capabilities) {
		ret = membridge_v2_receive_status(
			process.control_fd, MEMBRIDGE_V2_FINAL_READY,
			MEMBRIDGE_V2_STARTUP_TIMEOUT_MS, process.pid,
			config->gateway_uid, config->gateway_uid, bootstrap.nonce,
			&status);
		check_result(ret == 0 && status == -EPROTO,
			     "gateway rejects bootstrap with missing capability");
	} else {
		ret = membridge_v2_receive_status(
			process.control_fd, MEMBRIDGE_V2_FINAL_READY,
			MEMBRIDGE_V2_STARTUP_TIMEOUT_MS, process.pid,
			config->gateway_uid, config->gateway_uid, bootstrap.nonce,
			&status);
		check_result(ret == 0 && status == 0,
			     "gateway accepts valid bootstrap and listener");
		if (!ret && !status)
			check_result(test_proxy_info_id_zero(
				     socket_path, config->proxy_uid,
				     &bootstrap) == 0,
				     "gateway accepts proxy INFO request_id zero");
	}
	membridge_v2_wipe(&bootstrap, sizeof(bootstrap));
	membridge_v2_wipe(packet, sizeof(packet));
out:
	if (listener_fd >= 0)
		close(listener_fd);
	close(process.control_fd);
	check_result(stop_process(process.pid) == 0,
		     "bootstrap test gateway is reaped");
	check_result(remove_test_path(socket_path) == 0,
		     "bootstrap test socket is removed");
}

static void exec_worker_failure_child(
	const struct process_test_config *config, const char *missing_gateway,
	const char *socket_path, const char *token_path)
{
	char gateway_uid[32];
	char proxy_uid[32];
	char *arguments[17];
	char *environment[] = { NULL };

	(void)snprintf(gateway_uid, sizeof(gateway_uid), "%u",
		       (unsigned int)config->gateway_uid);
	(void)snprintf(proxy_uid, sizeof(proxy_uid), "%u",
		       (unsigned int)config->proxy_uid);
	arguments[0] = (char *)"membridge_worker_test";
	arguments[1] = (char *)"--gateway";
	arguments[2] = (char *)missing_gateway;
	arguments[3] = (char *)"--unix-socket";
	arguments[4] = (char *)socket_path;
	arguments[5] = (char *)"--token-file";
	arguments[6] = (char *)token_path;
	arguments[7] = (char *)"--gateway-uid";
	arguments[8] = gateway_uid;
	arguments[9] = (char *)"--proxy-uid";
	arguments[10] = proxy_uid;
	arguments[11] = (char *)"--require-session-gate";
	arguments[12] = (char *)"--require-token-file";
	arguments[13] = (char *)"--test-allow-unconfined";
	arguments[14] = NULL;
	execve(config->worker_path, arguments, environment);
	_exit(126);
}

static void test_worker_exec_failure(const struct process_test_config *config,
				     const char *missing_gateway,
				     const char *socket_path,
				     const char *token_path)
{
	const struct timespec delay = {
		.tv_sec = 0,
		.tv_nsec = TEST_WAIT_NS,
	};
	unsigned int index;
	pid_t child;
	int status = 0;
	int reaped = 0;

	if (remove_test_path(socket_path) || remove_test_path(token_path)) {
		check_result(0, "worker exec failure fixtures start absent");
		return;
	}
	child = fork();
	if (child < 0) {
		check_result(0, "worker exec failure fork");
		return;
	}
	if (!child)
		exec_worker_failure_child(config, missing_gateway, socket_path,
					  token_path);
	for (index = 0; index < TEST_WAIT_POLLS; index++) {
		pid_t waited = waitpid(child, &status, WNOHANG);

		if (waited == child) {
			reaped = 1;
			break;
		}
		if (waited < 0 && errno != EINTR)
			break;
		(void)nanosleep(&delay, NULL);
	}
	if (!reaped) {
		(void)kill(child, SIGKILL);
		(void)waitpid(child, &status, 0);
	}
	check_result(reaped && WIFEXITED(status) && WEXITSTATUS(status) == 1,
		     "worker fails closed when gateway exec fails");
	check_result(access(socket_path, F_OK) < 0 && errno == ENOENT,
		     "exec failure occurs before listener creation");
	check_result(access(token_path, F_OK) < 0 && errno == ENOENT,
		     "exec failure does not create token file");
	check_result(remove_test_path(token_path) == 0,
		     "worker exec failure token fixture is removed");
	check_result(remove_test_path(missing_gateway) == 0,
		     "worker exec failure gateway fixture is removed");
}

int main(int argc, char **argv)
{
	struct process_test_config config;
	char missing_gateway[sizeof(((struct sockaddr_un *)0)->sun_path)];
	char socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
	char token_path[sizeof(((struct sockaddr_un *)0)->sun_path)];

	if (parse_arguments(argc, argv, &config)) {
		usage(argv[0]);
		return 2;
	}
	if (getuid() != 0 || geteuid() != 0) {
		fprintf(stderr, "process tests require root\n");
		return 2;
	}
	if (validate_runtime_directory(config.runtime_dir) ||
	    build_runtime_path(socket_path, sizeof(socket_path),
			       config.runtime_dir, "v2-process-test.sock") ||
	    build_runtime_path(token_path, sizeof(token_path),
			       config.runtime_dir, "v2-missing.token") ||
	    build_runtime_path(missing_gateway, sizeof(missing_gateway),
			       config.runtime_dir, "v2-missing-gateway")) {
		fprintf(stderr, "invalid process test runtime directory\n");
		return 2;
	}
	if (access(missing_gateway, F_OK) == 0 || access(token_path, F_OK) == 0) {
		fprintf(stderr, "process test missing-file fixtures already exist\n");
		return 2;
	}
	test_gateway_fd_leak(&config, socket_path);
	test_gateway_bad_stdio(&config, socket_path);
	test_gateway_wrong_uid(&config, socket_path);
	test_gateway_bootstrap(&config, socket_path, 1);
	test_gateway_bootstrap(&config, socket_path, 0);
	test_worker_exec_failure(&config, missing_gateway, socket_path, token_path);
	check_result(remove_test_path(socket_path) == 0,
		     "process suite socket is absent after cleanup");
	if (failures) {
		fprintf(stderr, "%u process test(s) failed\n", failures);
		return 1;
	}
	fprintf(stderr, "all v2 process boundary tests passed\n");
	return 0;
}
