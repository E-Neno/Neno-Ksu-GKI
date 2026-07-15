// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include "membridge_v2_common.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned int failures;
static unsigned int skips;

static void check_result(int condition, const char *name)
{
	if (condition)
		return;
	fprintf(stderr, "FAIL: %s\n", name);
	failures++;
}

static void skip_result(const char *name)
{
	fprintf(stderr, "SKIP: %s\n", name);
	skips++;
}

static void make_valid_bootstrap(struct membridge_v2_bootstrap *bootstrap)
{
	size_t index;

	memset(bootstrap, 0, sizeof(*bootstrap));
	bootstrap->worker_pid = 1234;
	bootstrap->gateway_uid = 61001;
	bootstrap->proxy_uid = 61002;
	bootstrap->flags = MEMBRIDGE_V2_FLAG_UNIX_LISTENER;
	bootstrap->capabilities = MEMBRIDGE_V2_REQUIRED_CAPABILITIES;
	for (index = 0; index < sizeof(bootstrap->nonce); index++)
		bootstrap->nonce[index] = (uint8_t)(index + 1);
	for (index = 0; index < sizeof(bootstrap->token); index++)
		bootstrap->token[index] = (uint8_t)(0x80U + index);
}

static void expect_bootstrap_rejected(
	const uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE], const char *name)
{
	struct membridge_v2_bootstrap decoded;
	const uint8_t *bytes = (const uint8_t *)&decoded;
	size_t index;
	int all_zero = 1;

	memset(&decoded, 0xa5, sizeof(decoded));
	check_result(membridge_v2_decode_bootstrap(packet, &decoded) == -EPROTO,
		     name);
	for (index = 0; index < sizeof(decoded); index++)
		all_zero &= bytes[index] == 0;
	check_result(all_zero, "rejected bootstrap output is wiped");
}

static void test_bootstrap_validation(void)
{
	struct membridge_v2_bootstrap bootstrap;
	struct membridge_v2_bootstrap decoded;
	uint8_t valid[MEMBRIDGE_V2_BOOTSTRAP_SIZE];
	uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE];

	make_valid_bootstrap(&bootstrap);
	membridge_v2_encode_bootstrap(valid, &bootstrap);
	check_result(membridge_v2_decode_bootstrap(valid, &decoded) == 0,
		     "valid bootstrap decodes");
	check_result(decoded.worker_pid == bootstrap.worker_pid &&
		     decoded.gateway_uid == bootstrap.gateway_uid &&
		     decoded.proxy_uid == bootstrap.proxy_uid &&
		     decoded.flags == bootstrap.flags &&
		     decoded.capabilities == bootstrap.capabilities &&
		     decoded.port == 0 &&
		     !memcmp(decoded.nonce, bootstrap.nonce,
			     sizeof(decoded.nonce)) &&
		     !memcmp(decoded.token, bootstrap.token,
			     sizeof(decoded.token)),
		     "decoded bootstrap fields match");

	memcpy(packet, valid, sizeof(packet));
	packet[0] ^= 1;
	expect_bootstrap_rejected(packet, "bootstrap rejects bad magic");
	memcpy(packet, valid, sizeof(packet));
	packet[5] ^= 1;
	expect_bootstrap_rejected(packet, "bootstrap rejects bad version");
	memcpy(packet, valid, sizeof(packet));
	packet[7] ^= 1;
	expect_bootstrap_rejected(packet, "bootstrap rejects bad type");
	memcpy(packet, valid, sizeof(packet));
	memset(packet + 8, 0, 4);
	expect_bootstrap_rejected(packet, "bootstrap rejects zero worker pid");
	memcpy(packet, valid, sizeof(packet));
	memset(packet + 12, 0, 4);
	expect_bootstrap_rejected(packet, "bootstrap rejects zero gateway uid");
	memcpy(packet, valid, sizeof(packet));
	memset(packet + 16, 0, 4);
	expect_bootstrap_rejected(packet, "bootstrap rejects zero proxy uid");
	memcpy(packet, valid, sizeof(packet));
	membridge_store_be32(packet + 20, 0);
	expect_bootstrap_rejected(packet, "bootstrap requires Unix listener flag");
	memcpy(packet, valid, sizeof(packet));
	membridge_store_be32(packet + 20, 0x80000001U);
	expect_bootstrap_rejected(packet, "bootstrap rejects unknown flag");
	memcpy(packet, valid, sizeof(packet));
	membridge_store_be32(packet + 24,
			     MEMBRIDGE_V2_REQUIRED_CAPABILITIES &
				     ~MEMBRIDGE_CAP_SESSION_GATE);
	expect_bootstrap_rejected(packet, "bootstrap requires session gate cap");
	memcpy(packet, valid, sizeof(packet));
	membridge_store_be16(packet + 28, 1);
	expect_bootstrap_rejected(packet, "Unix bootstrap rejects nonzero port");
	memcpy(packet, valid, sizeof(packet));
	membridge_store_be16(packet + 30, 1);
	expect_bootstrap_rejected(packet, "bootstrap rejects reserved bits");
	memcpy(packet, valid, sizeof(packet));
	memset(packet + 32, 0, MEMBRIDGE_V2_NONCE_SIZE);
	expect_bootstrap_rejected(packet, "bootstrap rejects zero nonce");
	memcpy(packet, valid, sizeof(packet));
	memset(packet + 48, 0, MEMBRIDGE_TOKEN_SIZE);
	expect_bootstrap_rejected(packet, "bootstrap rejects zero token");
	memcpy(packet, valid, sizeof(packet));
	memcpy(packet + 16, packet + 12, 4);
	expect_bootstrap_rejected(packet, "bootstrap rejects shared uid by default");
	membridge_store_be32(packet + 20,
			     MEMBRIDGE_V2_FLAG_UNIX_LISTENER |
				     MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST);
	check_result(membridge_v2_decode_bootstrap(packet, &decoded) == 0,
		     "explicit shared uid test bootstrap decodes");
	memcpy(packet, valid, sizeof(packet));
	membridge_store_be32(packet + 20,
			     MEMBRIDGE_V2_FLAG_UNIX_LISTENER |
				     MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST);
	expect_bootstrap_rejected(packet,
			  "shared uid flag requires matching identities");
}

static void test_runtime_header_validation(void)
{
	struct membridge_v2_runtime_header header;
	uint8_t packet[MEMBRIDGE_V2_RUNTIME_HEADER_SIZE + 8];

	membridge_v2_encode_runtime_header(
		packet, MEMBRIDGE_V2_BATCH_REQUEST, 7, 8, 0);
	check_result(membridge_v2_decode_runtime_header(
			     packet, sizeof(packet), MEMBRIDGE_V2_BATCH_REQUEST,
			     &header) == 0 &&
		     header.request_id == 7 && header.payload_size == 8 &&
		     header.status == 0,
		     "valid runtime request header decodes");
	packet[0] ^= 1;
	check_result(membridge_v2_decode_runtime_header(
			     packet, sizeof(packet), MEMBRIDGE_V2_BATCH_REQUEST,
			     &header) == -EPROTO,
		     "runtime header rejects bad magic");
	packet[0] ^= 1;
	membridge_store_be32(packet + 8, 0);
	check_result(membridge_v2_decode_runtime_header(
			     packet, sizeof(packet), MEMBRIDGE_V2_BATCH_REQUEST,
			     &header) == -EPROTO,
		     "runtime header rejects zero request id");
	membridge_store_be32(packet + 8, 7);
	membridge_store_be32(packet + 16, (uint32_t)-EIO);
	check_result(membridge_v2_decode_runtime_header(
			     packet, sizeof(packet), MEMBRIDGE_V2_BATCH_REQUEST,
			     &header) == -EPROTO,
		     "runtime request rejects nonzero status");
	membridge_store_be32(packet + 16, 0);
	membridge_store_be32(packet + 20, 1);
	check_result(membridge_v2_decode_runtime_header(
			     packet, sizeof(packet), MEMBRIDGE_V2_BATCH_REQUEST,
			     &header) == -EPROTO,
		     "runtime header rejects reserved bits");
	membridge_store_be32(packet + 20, 0);
	check_result(membridge_v2_decode_runtime_header(
			     packet, MEMBRIDGE_V2_RUNTIME_HEADER_SIZE,
			     MEMBRIDGE_V2_BATCH_REQUEST, &header) == -EPROTO,
		     "runtime header rejects truncated payload");
	membridge_v2_encode_runtime_header(
		packet, MEMBRIDGE_V2_BATCH_RESPONSE, 9, 8, -EIO);
	check_result(membridge_v2_decode_runtime_header(
			     packet, sizeof(packet), MEMBRIDGE_V2_BATCH_RESPONSE,
			     &header) == -EPROTO,
		     "error runtime response rejects payload");
	membridge_v2_encode_runtime_header(
		packet, MEMBRIDGE_V2_BATCH_RESPONSE, 9, 0, -EIO);
	check_result(membridge_v2_decode_runtime_header(
			     packet, MEMBRIDGE_V2_RUNTIME_HEADER_SIZE,
			     MEMBRIDGE_V2_BATCH_RESPONSE, &header) == 0 &&
		     header.status == -EIO,
		     "error runtime response without payload decodes");
}

static int make_control_pair(int sockets[2])
{
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets) < 0)
		return -errno;
	if (membridge_v2_enable_passcred(sockets[1])) {
		close(sockets[0]);
		close(sockets[1]);
		return -EIO;
	}
	return 0;
}

static void test_status_credentials(void)
{
	uint8_t nonce[MEMBRIDGE_V2_NONCE_SIZE];
	uint8_t packet[MEMBRIDGE_V2_STATUS_SIZE] = { 0 };
	int sockets[2];
	int32_t status;
	uid_t wrong_uid;

	memset(nonce, 0x5a, sizeof(nonce));
	if (make_control_pair(sockets)) {
		check_result(0, "status socketpair setup");
		return;
	}
	check_result(membridge_v2_send_status(
			     sockets[0], MEMBRIDGE_V2_FINAL_READY, 0, getpid(),
			     nonce) == 0,
		     "status packet sends");
	check_result(membridge_v2_receive_status(
			     sockets[1], MEMBRIDGE_V2_FINAL_READY, 1000, getpid(),
			     getuid(), getgid(), nonce, &status) == 0 &&
		     status == 0,
		     "status validates kernel credentials");
	close(sockets[0]);
	close(sockets[1]);

	if (make_control_pair(sockets)) {
		check_result(0, "wrong uid status socketpair setup");
		return;
	}
	check_result(membridge_v2_send_status(
			     sockets[0], MEMBRIDGE_V2_FINAL_READY, 0, getpid(),
			     nonce) == 0,
		     "wrong uid status packet sends");
	wrong_uid = getuid() == UINT_MAX ? getuid() - 1 : getuid() + 1;
	check_result(membridge_v2_receive_status(
			     sockets[1], MEMBRIDGE_V2_FINAL_READY, 1000, getpid(),
			     wrong_uid, getgid(), nonce, &status) == -EACCES,
		     "status rejects wrong uid");
	close(sockets[0]);
	close(sockets[1]);

	if (make_control_pair(sockets)) {
		check_result(0, "invalid errno status socketpair setup");
		return;
	}
	membridge_store_be32(packet, MEMBRIDGE_V2_CONTROL_MAGIC);
	membridge_store_be16(packet + 4, MEMBRIDGE_V2_CONTROL_VERSION);
	membridge_store_be16(packet + 6, MEMBRIDGE_V2_FINAL_READY);
	membridge_store_be32(packet + 8, (uint32_t)-5000);
	membridge_store_be32(packet + 12, (uint32_t)getpid());
	memcpy(packet + 16, nonce, sizeof(nonce));
	check_result(membridge_v2_send_packet(
			     sockets[0], packet, sizeof(packet)) == 0,
		     "invalid errno status packet sends");
	check_result(membridge_v2_receive_status(
			     sockets[1], MEMBRIDGE_V2_FINAL_READY, 1000, getpid(),
			     getuid(), getgid(), nonce, &status) == -EPROTO,
		     "status rejects out-of-range errno");
	close(sockets[0]);
	close(sockets[1]);
}

static int count_open_fds(void)
{
	struct dirent *entry;
	DIR *directory = opendir("/proc/self/fd");
	int directory_fd;
	int count = 0;

	if (!directory)
		return -1;
	directory_fd = dirfd(directory);
	while ((entry = readdir(directory)) != NULL) {
		char *end;
		long fd;

		errno = 0;
		fd = strtol(entry->d_name, &end, 10);
		if (!errno && *entry->d_name && !*end && fd >= 0 &&
		    fd != directory_fd)
			count++;
	}
	closedir(directory);
	return count;
}

static int send_two_fds(int socket_fd, int first_fd, int second_fd)
{
	union {
		struct cmsghdr align;
		char bytes[CMSG_SPACE(2 * sizeof(int))];
	} control;
	char byte = 'x';
	int fds[2] = { first_fd, second_fd };
	struct iovec vector = {
		.iov_base = &byte,
		.iov_len = sizeof(byte),
	};
	struct msghdr message;
	struct cmsghdr *header;

	memset(&message, 0, sizeof(message));
	memset(&control, 0, sizeof(control));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.bytes;
	message.msg_controllen = sizeof(control);
	header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(fds));
	memcpy(CMSG_DATA(header), fds, sizeof(fds));
	return sendmsg(socket_fd, &message, MSG_NOSIGNAL) == 1 ? 0 : -1;
}

static void test_received_fd_cleanup(void)
{
	struct membridge_v2_peer_cred credentials;
	char byte = 0;
	int received_fd = -1;
	int sockets[2];
	int pipes[2];
	int before;
	int after;
	ssize_t read_size;

	if (make_control_pair(sockets)) {
		check_result(0, "SCM_RIGHTS cleanup socketpair setup");
		return;
	}
	if (pipe2(pipes, O_CLOEXEC) < 0) {
		check_result(0, "SCM_RIGHTS cleanup pipe setup");
		close(sockets[0]);
		close(sockets[1]);
		return;
	}
	before = count_open_fds();
	check_result(before >= 0 && send_two_fds(
					 sockets[0], pipes[0], pipes[1]) == 0,
		     "two SCM_RIGHTS fds send");
	read_size = membridge_v2_recv_packet_with_fd(
		sockets[1], &byte, sizeof(byte), 1000, &credentials, &received_fd);
	after = count_open_fds();
	check_result(read_size < 0 && received_fd == -1,
		     "multiple SCM_RIGHTS fds are rejected");
	check_result(before == after,
		     "rejected SCM_RIGHTS packet does not leak fds");
	close(pipes[0]);
	close(pipes[1]);
	close(sockets[0]);
	close(sockets[1]);

	if (make_control_pair(sockets)) {
		check_result(0, "unexpected SCM_RIGHTS socketpair setup");
		return;
	}
	if (pipe2(pipes, O_CLOEXEC) < 0) {
		check_result(0, "unexpected SCM_RIGHTS pipe setup");
		close(sockets[0]);
		close(sockets[1]);
		return;
	}
	before = count_open_fds();
	check_result(membridge_v2_send_packet_with_fd(
			     sockets[0], &byte, sizeof(byte), pipes[0]) == 0,
		     "unexpected SCM_RIGHTS fd sends");
	read_size = membridge_v2_recv_packet(
		sockets[1], &byte, sizeof(byte), 1000, &credentials);
	after = count_open_fds();
	check_result(read_size == -EPROTO && before == after,
		     "runtime receive closes unexpected fd");
	close(pipes[0]);
	close(pipes[1]);
	close(sockets[0]);
	close(sockets[1]);

	if (make_control_pair(sockets)) {
		check_result(0, "valid SCM_RIGHTS socketpair setup");
		return;
	}
	if (pipe2(pipes, O_CLOEXEC) < 0) {
		check_result(0, "valid SCM_RIGHTS pipe setup");
		close(sockets[0]);
		close(sockets[1]);
		return;
	}
	received_fd = -1;
	check_result(membridge_v2_send_packet_with_fd(
			     sockets[0], &byte, sizeof(byte), pipes[0]) == 0,
		     "valid SCM_RIGHTS fd sends");
	read_size = membridge_v2_recv_packet_with_fd(
		sockets[1], &byte, sizeof(byte), 1000, &credentials, &received_fd);
	check_result(read_size == 1 && received_fd >= 0 &&
		     (fcntl(received_fd, F_GETFD) & FD_CLOEXEC),
		     "single received fd is CLOEXEC");
	if (received_fd >= 0)
		close(received_fd);
	close(pipes[0]);
	close(pipes[1]);
	close(sockets[0]);
	close(sockets[1]);
}

static int create_bound_listener(const char *path, uid_t owner, mode_t mode,
				 int accepting)
{
	struct sockaddr_un address;
	int fd;
	int ret;

	if (unlink(path) < 0 && errno != ENOENT)
		return -errno;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -errno;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(address.sun_path)) {
		close(fd);
		return -ENAMETOOLONG;
	}
	memcpy(address.sun_path, path, strlen(path) + 1);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    chown(path, owner, owner) < 0 || chmod(path, mode) < 0 ||
	    (accepting && listen(fd, 4) < 0)) {
		ret = -errno;
		close(fd);
		(void)unlink(path);
		return ret;
	}
	return fd;
}

static int set_android_socket_environment(const char *name, int fd)
{
	char environment_name[NAME_MAX + sizeof("ANDROID_SOCKET_")];
	char descriptor[32];

	if (snprintf(environment_name, sizeof(environment_name),
		     "ANDROID_SOCKET_%s", name) >= (int)sizeof(environment_name) ||
	    snprintf(descriptor, sizeof(descriptor), "%d", fd) >=
		    (int)sizeof(descriptor))
		return -1;
	return setenv(environment_name, descriptor, 1);
}

static void test_init_socket_adoption(void)
{
	static const char socket_name[] = "membridge_v2_test";
	static const char environment_name[] =
		"ANDROID_SOCKET_membridge_v2_test";
	char directory[sizeof(((struct sockaddr_un *)0)->sun_path)];
	char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
	char wrong_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
	const uid_t owner = 61002;
	int adopted = -1;
	int fd = -1;
	int ret;

	if (snprintf(directory, sizeof(directory), "%s/init-socket-%d",
		     MEMBRIDGE_V2_TRUSTED_ROOT, (int)getpid()) >=
		    (int)sizeof(directory) ||
	    snprintf(path, sizeof(path), "%s/listener.sock", directory) >=
		    (int)sizeof(path) ||
	    snprintf(wrong_path, sizeof(wrong_path), "%s/wrong.sock", directory) >=
		    (int)sizeof(wrong_path)) {
		check_result(0, "init socket fixture paths fit");
		return;
	}
	if ((mkdir(directory, 0700) < 0 && errno != EEXIST) ||
	    chown(directory, 0, 0) < 0 || chmod(directory, 0700) < 0) {
		check_result(0, "init socket fixture directory");
		return;
	}
	(void)unsetenv(environment_name);
	check_result(membridge_v2_adopt_init_socket(
			     socket_name, path, owner, owner,
			     MEMBRIDGE_V2_SOCKET_MODE, &adopted) == -ENOENT &&
		     adopted == -1,
		     "init socket requires Android environment fd");
	check_result(setenv(environment_name, "invalid", 1) == 0 &&
		     membridge_v2_adopt_init_socket(
			     socket_name, path, owner, owner,
			     MEMBRIDGE_V2_SOCKET_MODE, &adopted) == -EINVAL &&
		     getenv(environment_name) == NULL,
		     "init socket rejects and removes invalid fd environment");

	fd = create_bound_listener(path, owner, 0660, 0);
	ret = fd >= 0 ? set_android_socket_environment(socket_name, fd) : -1;
	check_result(fd >= 0 && ret == 0 &&
		     membridge_v2_adopt_init_socket(
			     socket_name, path, owner, owner,
			     MEMBRIDGE_V2_SOCKET_MODE, &adopted) == -EPERM &&
		     fcntl(fd, F_GETFD) < 0 && errno == EBADF,
		     "init socket rejects wrong path mode and closes fd");
	(void)unlink(path);

	fd = create_bound_listener(path, owner, MEMBRIDGE_V2_SOCKET_MODE, 1);
	ret = fd >= 0 ? set_android_socket_environment(socket_name, fd) : -1;
	check_result(fd >= 0 && ret == 0 &&
		     membridge_v2_adopt_init_socket(
			     socket_name, path, owner, owner,
			     MEMBRIDGE_V2_SOCKET_MODE, &adopted) == -EINVAL &&
		     fcntl(fd, F_GETFD) < 0 && errno == EBADF,
		     "init socket rejects an already-listening fd");
	(void)unlink(path);

	fd = create_bound_listener(path, owner, MEMBRIDGE_V2_SOCKET_MODE, 0);
	ret = fd >= 0 ? set_android_socket_environment(socket_name, fd) : -1;
	check_result(fd >= 0 && ret == 0 &&
		     membridge_v2_adopt_init_socket(
			     socket_name, wrong_path, owner, owner,
			     MEMBRIDGE_V2_SOCKET_MODE, &adopted) ==
			     -EAFNOSUPPORT &&
		     fcntl(fd, F_GETFD) < 0 && errno == EBADF,
		     "init socket rejects a mismatched bound path");
	(void)unlink(path);

	fd = create_bound_listener(path, owner, MEMBRIDGE_V2_SOCKET_MODE, 0);
	ret = fd >= 0 ? set_android_socket_environment(socket_name, fd) : -1;
	adopted = -1;
	check_result(fd >= 0 && ret == 0 &&
		     membridge_v2_adopt_init_socket(
			     socket_name, path, owner, owner,
			     MEMBRIDGE_V2_SOCKET_MODE, &adopted) == 0 &&
		     adopted == fd && getenv(environment_name) == NULL,
		     "init socket adopts the exact bound non-listening fd");
	if (adopted >= 0) {
		check_result(membridge_v2_activate_listener(
				     adopted, path, owner, owner,
				     MEMBRIDGE_V2_SOCKET_MODE) == 0,
			     "adopted init socket activates after security checks");
		close(adopted);
	}
	check_result(unlink(path) == 0 && rmdir(directory) == 0,
		     "init socket fixtures are removed");
}

static void test_worker_capability_restriction(void)
{
	int report[2];
	pid_t child;
	int child_status;
	int result = -EIO;
	ssize_t read_size;

	if (pipe2(report, O_CLOEXEC) < 0) {
		check_result(0, "worker capability report pipe");
		return;
	}
	child = fork();
	if (child < 0) {
		check_result(0, "worker capability fork");
		close(report[0]);
		close(report[1]);
		return;
	}
	if (!child) {
		close(report[0]);
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0)
			result = -errno;
		else
			result = membridge_v2_restrict_worker_capabilities();
		(void)write(report[1], &result, sizeof(result));
		_exit(0);
	}
	close(report[1]);
	read_size = read(report[0], &result, sizeof(result));
	close(report[0]);
	check_result(waitpid(child, &child_status, 0) == child &&
		     WIFEXITED(child_status) && WEXITSTATUS(child_status) == 0 &&
		     read_size == (ssize_t)sizeof(result) && result == 0,
		     "root worker retains only CAP_KILL and CAP_SYS_PTRACE");
}

static void build_status_text(char *buffer, size_t size, uid_t uid, gid_t gid,
			      const char *groups, const char *cap_eff,
			      const char *cap_bnd, const char *no_new_privs)
{
	(void)snprintf(buffer, size,
		       "Name:\ttest\n"
		       "Uid:\t%u\t%u\t%u\t%u\n"
		       "Gid:\t%u\t%u\t%u\t%u\n"
		       "Groups:\t%s\n"
		       "CapInh:\t0000000000000000\n"
		       "CapPrm:\t0000000000000000\n"
		       "CapEff:\t%s\n"
		       "CapBnd:\t%s\n"
		       "CapAmb:\t0000000000000000\n"
		       "NoNewPrivs:\t%s\n",
		       (unsigned int)uid, (unsigned int)uid, (unsigned int)uid,
		       (unsigned int)uid, (unsigned int)gid, (unsigned int)gid,
		       (unsigned int)gid, (unsigned int)gid, groups, cap_eff,
		       cap_bnd, no_new_privs);
}

static void test_process_status_validation(void)
{
	char status[1024];
	const uid_t uid = 61001;
	const gid_t gid = 61001;

	build_status_text(status, sizeof(status), uid, gid, "",
			  "0000000000000000", "0000000000000000", "1");
	check_result(membridge_v2_validate_process_status_text(
			     status, uid, gid) == 0,
		     "zero capability status validates");
	build_status_text(status, sizeof(status), uid, gid, "",
			  "0000000000000001", "0000000000000000", "1");
	check_result(membridge_v2_validate_process_status_text(
			     status, uid, gid) == -EPERM,
		     "nonzero effective capability is rejected");
	build_status_text(status, sizeof(status), uid, gid, "",
			  "0000000000000000", "0000000000000001", "1");
	check_result(membridge_v2_validate_process_status_text(
			     status, uid, gid) == -EPERM,
		     "nonzero bounding capability is rejected");
	build_status_text(status, sizeof(status), uid, gid, "3003",
			  "0000000000000000", "0000000000000000", "1");
	check_result(membridge_v2_validate_process_status_text(
			     status, uid, gid) == -EPERM,
		     "supplementary group is rejected");
	build_status_text(status, sizeof(status), uid, gid, "",
			  "0000000000000000", "0000000000000000", "0");
	check_result(membridge_v2_validate_process_status_text(
			     status, uid, gid) == -EPERM,
		     "NoNewPrivs zero is rejected");
	build_status_text(status, sizeof(status), uid + 1, gid, "",
			  "0000000000000000", "0000000000000000", "1");
	check_result(membridge_v2_validate_process_status_text(
			     status, uid, gid) == -EPERM,
		     "wrong uid status is rejected");
}

enum stdio_test_case {
	STDIO_TEST_CLEAN,
	STDIO_TEST_BAD_DEVICE,
	STDIO_TEST_CLOEXEC,
	STDIO_TEST_MISSING,
	STDIO_TEST_HARDENED,
};

static int run_stdio_test(enum stdio_test_case test_case)
{
	int report[2];
	pid_t child;
	int child_status;
	int result = -EIO;
	ssize_t read_size;

	if (pipe2(report, O_CLOEXEC) < 0)
		return -errno;
	child = fork();
	if (child < 0) {
		result = -errno;
		close(report[0]);
		close(report[1]);
		return result;
	}
	if (!child) {
		int fd;

		close(report[0]);
		for (fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++)
			close(fd);
		result = membridge_v2_prepare_null_stdio();
		if (!result && test_case == STDIO_TEST_BAD_DEVICE) {
			fd = open("/dev/zero", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
			if (fd < 0)
				result = -errno;
			else {
				if (dup3(fd, STDOUT_FILENO, 0) < 0)
					result = -errno;
				close(fd);
			}
		}
		if (!result && test_case == STDIO_TEST_CLOEXEC)
			result = membridge_v2_set_cloexec(STDERR_FILENO, 1);
		if (!result && test_case == STDIO_TEST_MISSING)
			close(STDIN_FILENO);
		if (!result && test_case == STDIO_TEST_HARDENED)
			result = membridge_v2_harden_null_stdio();
		else if (!result)
			result = membridge_v2_verify_null_stdio(0);
		(void)write(report[1], &result, sizeof(result));
		_exit(0);
	}
	close(report[1]);
	read_size = read(report[0], &result, sizeof(result));
	close(report[0]);
	if (waitpid(child, &child_status, 0) != child ||
	    !WIFEXITED(child_status) || WEXITSTATUS(child_status) != 0 ||
	    read_size != (ssize_t)sizeof(result))
		return -EIO;
	return result;
}

static void test_null_stdio_validation(void)
{
	check_result(run_stdio_test(STDIO_TEST_CLEAN) == 0,
		     "closed stdio is rebuilt as verified /dev/null");
	check_result(run_stdio_test(STDIO_TEST_BAD_DEVICE) == -EPERM,
		     "stdio rejects wrong character device");
	check_result(run_stdio_test(STDIO_TEST_CLOEXEC) == -EPERM,
		     "stdio rejects CLOEXEC descriptor");
	check_result(run_stdio_test(STDIO_TEST_MISSING) == -EBADF,
		     "stdio rejects missing descriptor");
	check_result(run_stdio_test(STDIO_TEST_HARDENED) == 0,
		     "verified stdio is hardened with CLOEXEC");
}

static void test_high_fd_cleanup(void)
{
	struct rlimit limit;
	int report[2];
	pid_t child;
	unsigned char result = 0;
	ssize_t read_size;

	if (pipe2(report, O_CLOEXEC) < 0) {
		check_result(0, "high fd cleanup report pipe");
		return;
	}
	child = fork();
	if (child < 0) {
		check_result(0, "high fd cleanup fork");
		close(report[0]);
		close(report[1]);
		return;
	}
	if (!child) {
		int kept = report[1];
		int high_fd;
		struct rlimit lowered;

		close(report[0]);
		if (getrlimit(RLIMIT_NOFILE, &limit) < 0 ||
		    limit.rlim_max <= 65537) {
			result = 2;
			(void)write(report[1], &result, 1);
			_exit(0);
		}
		limit.rlim_cur = limit.rlim_max;
		if (setrlimit(RLIMIT_NOFILE, &limit) < 0) {
			result = 2;
			(void)write(report[1], &result, 1);
			_exit(0);
		}
		high_fd = fcntl(report[1], F_DUPFD_CLOEXEC, 65537);
		if (high_fd < 0) {
			result = 2;
			(void)write(report[1], &result, 1);
			_exit(0);
		}
		lowered.rlim_cur = 64;
		lowered.rlim_max = limit.rlim_max;
		if (setrlimit(RLIMIT_NOFILE, &lowered) < 0 ||
		    membridge_v2_close_fds_except(&kept, 1) ||
		    !(fcntl(high_fd, F_GETFD) < 0 && errno == EBADF) ||
		    membridge_v2_verify_only_fds(&kept, 1))
			result = 1;
		(void)write(report[1], &result, 1);
		_exit(0);
	}
	close(report[1]);
	read_size = read(report[0], &result, 1);
	close(report[0]);
	(void)waitpid(child, NULL, 0);
	if (read_size == 1 && result == 2)
		skip_result("high fd cleanup (rlimit too low)");
	else
		check_result(read_size == 1 && result == 0,
			     "fd cleanup closes inherited fd above 65535");
}

int main(void)
{
	test_bootstrap_validation();
	test_runtime_header_validation();
	test_status_credentials();
	test_received_fd_cleanup();
	test_init_socket_adoption();
	test_process_status_validation();
	test_worker_capability_restriction();
	test_null_stdio_validation();
	test_high_fd_cleanup();
	if (failures) {
		fprintf(stderr, "%u test(s) failed; %u skipped\n", failures, skips);
		return 1;
	}
	fprintf(stderr, "all v2 common tests passed; %u skipped\n", skips);
	return 0;
}
