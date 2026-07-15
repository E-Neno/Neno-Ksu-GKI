// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include "membridge_v2_common.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <linux/capability.h>
#include <linux/limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fsuid.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

volatile sig_atomic_t membridge_v2_stop_requested;
volatile sig_atomic_t membridge_v2_interrupt_fd = -1;

_Static_assert(MEMBRIDGE_V2_BOOTSTRAP_SIZE == 80U,
	       "v2 bootstrap wire size must remain 80 bytes");
_Static_assert(MEMBRIDGE_V2_STATUS_SIZE == 32U,
	       "v2 status wire size must remain 32 bytes");
_Static_assert(MEMBRIDGE_V2_RUNTIME_HEADER_SIZE == 24U,
	       "v2 runtime header wire size must remain 24 bytes");

void membridge_v2_wipe(void *data, size_t size)
{
	volatile uint8_t *cursor = data;

	while (size--)
		*cursor++ = 0;
}

int membridge_v2_bytes_are_zero(const uint8_t *data, size_t size)
{
	uint8_t combined = 0;

	if (!data)
		return 0;
	while (size--)
		combined |= *data++;
	return combined == 0;
}

static void handle_termination_signal(int signal_number)
{
	int saved_errno = errno;
	int fd;

	(void)signal_number;
	membridge_v2_stop_requested = 1;
	fd = membridge_v2_interrupt_fd;
	membridge_v2_interrupt_fd = -1;
	if (fd >= 0)
		close(fd);
	errno = saved_errno;
}

int membridge_v2_install_signal_handlers(void)
{
	struct sigaction action;
	sigset_t unblocked;

	sigemptyset(&unblocked);
	sigaddset(&unblocked, SIGTERM);
	sigaddset(&unblocked, SIGINT);
	sigaddset(&unblocked, SIGHUP);
	sigaddset(&unblocked, SIGCHLD);
	if (sigprocmask(SIG_UNBLOCK, &unblocked, NULL) < 0)
		return -errno;

	memset(&action, 0, sizeof(action));
	action.sa_handler = handle_termination_signal;
	sigemptyset(&action.sa_mask);
	sigaddset(&action.sa_mask, SIGTERM);
	sigaddset(&action.sa_mask, SIGINT);
	sigaddset(&action.sa_mask, SIGHUP);
	if (sigaction(SIGTERM, &action, NULL) < 0 ||
	    sigaction(SIGINT, &action, NULL) < 0 ||
	    sigaction(SIGHUP, &action, NULL) < 0)
		return -errno;

	memset(&action, 0, sizeof(action));
	action.sa_handler = SIG_IGN;
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGPIPE, &action, NULL) < 0)
		return -errno;
	action.sa_handler = SIG_DFL;
	if (sigaction(SIGCHLD, &action, NULL) < 0)
		return -errno;
	return 0;
}

int membridge_v2_write_stream(int fd, const void *data, size_t size)
{
	const uint8_t *cursor = data;

	while (size) {
		ssize_t written = send(fd, cursor, size, MSG_NOSIGNAL);

		if (written < 0) {
			if (errno == EINTR && !membridge_v2_stop_requested)
				continue;
			return -errno;
		}
		if (!written)
			return -EPIPE;
		cursor += written;
		size -= (size_t)written;
	}
	return 0;
}

int membridge_v2_read_stream_exact(int fd, void *data, size_t size)
{
	uint8_t *cursor = data;
	size_t done = 0;

	while (done < size) {
		ssize_t read_size = read(fd, cursor + done, size - done);

		if (read_size < 0) {
			if (errno == EINTR && !membridge_v2_stop_requested)
				continue;
			return -errno;
		}
		if (!read_size)
			return done ? -ECONNRESET : 0;
		done += (size_t)read_size;
	}
	return 1;
}

int membridge_v2_fill_random(void *data, size_t size)
{
	uint8_t *cursor = data;
	size_t done = 0;

	while (done < size) {
		ssize_t read_size = getrandom(cursor + done, size - done, 0);

		if (read_size < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (!read_size)
			return -EIO;
		done += (size_t)read_size;
	}
	return 0;
}

int membridge_v2_constant_time_equal(const uint8_t *left,
				     const uint8_t *right, size_t size)
{
	uint8_t difference = 0;

	while (size--)
		difference |= *left++ ^ *right++;
	return difference == 0;
}

int membridge_v2_enable_passcred(int fd)
{
	const int enabled = 1;

	if (setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &enabled,
		       sizeof(enabled)) < 0)
		return -errno;
	return 0;
}

int membridge_v2_get_peer_credentials(
	int fd, struct membridge_v2_peer_cred *credentials)
{
	struct ucred peer = { 0 };
	socklen_t size = sizeof(peer);

	if (!credentials)
		return -EINVAL;
	memset(credentials, 0, sizeof(*credentials));
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0)
		return -errno;
	if (size != sizeof(peer) || peer.pid <= 0)
		return -EPROTO;
	credentials->pid = peer.pid;
	credentials->uid = peer.uid;
	credentials->gid = peer.gid;
	return 0;
}

int membridge_v2_peer_matches(const struct membridge_v2_peer_cred *credentials,
			      pid_t pid, uid_t uid, gid_t gid)
{
	return credentials && pid > 0 && credentials->pid == pid &&
	       credentials->uid == uid && credentials->gid == gid;
}

int membridge_v2_send_packet(int fd, const void *packet, size_t size)
{
	ssize_t written;

	if (!packet || !size)
		return -EINVAL;
	do {
		written = send(fd, packet, size, MSG_NOSIGNAL);
	} while (written < 0 && errno == EINTR &&
		 !membridge_v2_stop_requested);
	if (written < 0)
		return -errno;
	return written == (ssize_t)size ? 0 : -EIO;
}

int membridge_v2_send_packet_with_fd(int fd, const void *packet, size_t size,
				     int passed_fd)
{
	union {
		struct cmsghdr align;
		char bytes[CMSG_SPACE(sizeof(passed_fd))];
	} control;
	struct iovec vector = {
		.iov_base = (void *)packet,
		.iov_len = size,
	};
	struct msghdr message;
	struct cmsghdr *header;
	ssize_t written;

	if (!packet || !size || passed_fd < 0)
		return -EINVAL;
	memset(&message, 0, sizeof(message));
	memset(&control, 0, sizeof(control));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.bytes;
	message.msg_controllen = sizeof(control);
	header = CMSG_FIRSTHDR(&message);
	if (!header)
		return -EIO;
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(passed_fd));
	memcpy(CMSG_DATA(header), &passed_fd, sizeof(passed_fd));
	do {
		written = sendmsg(fd, &message, MSG_NOSIGNAL);
	} while (written < 0 && errno == EINTR &&
		 !membridge_v2_stop_requested);
	if (written < 0)
		return -errno;
	return written == (ssize_t)size ? 0 : -EIO;
}

static int monotonic_milliseconds(int64_t *value)
{
	struct timespec now = { 0 };

	if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
		return -errno;
	*value = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
	return 0;
}

static int wait_for_packet(int fd, int timeout_ms)
{
	struct pollfd event = {
		.fd = fd,
		.events = POLLIN,
	};
	int64_t deadline = 0;
	int ret;

	ret = monotonic_milliseconds(&deadline);
	if (ret)
		return ret;
	deadline += timeout_ms;
	for (;;) {
		int64_t now = 0;
		int remaining;

		if (membridge_v2_stop_requested)
			return -EINTR;
		ret = monotonic_milliseconds(&now);
		if (ret)
			return ret;
		if (now >= deadline)
			return -ETIMEDOUT;
		remaining = (int)(deadline - now);
		ret = poll(&event, 1, remaining);
		if (ret < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (!ret)
			continue;
		if (event.revents & (POLLERR | POLLNVAL))
			return -EIO;
		if (!(event.revents & (POLLIN | POLLHUP)))
			return -EIO;
		return 0;
	}
}

static size_t rights_count(const struct msghdr *message,
			   const struct cmsghdr *header)
{
	const unsigned char *control_end;
	const unsigned char *data;
	size_t declared;
	size_t available;

	if (header->cmsg_len < CMSG_LEN(0))
		return 0;
	data = (const unsigned char *)CMSG_DATA((struct cmsghdr *)header);
	control_end = (const unsigned char *)message->msg_control +
		      message->msg_controllen;
	if (data > control_end)
		return 0;
	declared = header->cmsg_len - CMSG_LEN(0);
	available = (size_t)(control_end - data);
	if (declared > available)
		declared = available;
	return declared / sizeof(int);
}

static void close_all_received_fds(struct msghdr *message)
{
	struct cmsghdr *header;

	for (header = CMSG_FIRSTHDR(message); header;
	     header = CMSG_NXTHDR(message, header)) {
		size_t count;
		size_t index;
		const unsigned char *data;

		if (header->cmsg_level != SOL_SOCKET ||
		    header->cmsg_type != SCM_RIGHTS)
			continue;
		count = rights_count(message, header);
		data = (const unsigned char *)CMSG_DATA(header);
		for (index = 0; index < count; index++) {
			int received_fd;

			memcpy(&received_fd, data + index * sizeof(received_fd),
			       sizeof(received_fd));
			if (received_fd >= 0)
				close(received_fd);
		}
	}
}

static ssize_t receive_packet(int fd, void *packet, size_t capacity,
			      int timeout_ms,
			      struct membridge_v2_peer_cred *credentials,
			      int *received_fd)
{
	union {
		struct cmsghdr align;
		char bytes[CMSG_SPACE(sizeof(struct ucred)) +
			   CMSG_SPACE(sizeof(int))];
	} control;
	struct iovec vector = {
		.iov_base = packet,
		.iov_len = capacity,
	};
	struct msghdr message;
	struct cmsghdr *header;
	struct ucred received;
	int have_credentials = 0;
	int passed_fd = -1;
	ssize_t read_size;
	int ret;

	if (!packet || !capacity || !credentials || timeout_ms <= 0)
		return -EINVAL;
	memset(packet, 0, capacity);
	memset(credentials, 0, sizeof(*credentials));
	if (received_fd)
		*received_fd = -1;
	ret = wait_for_packet(fd, timeout_ms);
	if (ret)
		return ret;
	memset(&message, 0, sizeof(message));
	memset(&control, 0, sizeof(control));
	memset(&received, 0, sizeof(received));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control.bytes;
	message.msg_controllen = sizeof(control);
	do {
		read_size = recvmsg(fd, &message, MSG_TRUNC | MSG_CMSG_CLOEXEC);
	} while (read_size < 0 && errno == EINTR &&
		 !membridge_v2_stop_requested);
	if (read_size < 0)
		return -errno;
	if (!read_size) {
		close_all_received_fds(&message);
		return -ECONNRESET;
	}
	if ((message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) ||
	    read_size > (ssize_t)capacity) {
		close_all_received_fds(&message);
		return -EMSGSIZE;
	}
	for (header = CMSG_FIRSTHDR(&message); header;
	     header = CMSG_NXTHDR(&message, header)) {
		if (header->cmsg_level != SOL_SOCKET)
			goto protocol_error;
		if (header->cmsg_type == SCM_CREDENTIALS) {
			if (have_credentials ||
			    header->cmsg_len != CMSG_LEN(sizeof(received)))
				goto protocol_error;
			memcpy(&received, CMSG_DATA(header), sizeof(received));
			have_credentials = 1;
		} else if (header->cmsg_type == SCM_RIGHTS) {
			if (passed_fd >= 0 || rights_count(&message, header) != 1 ||
			    header->cmsg_len != CMSG_LEN(sizeof(passed_fd)))
				goto protocol_error;
			memcpy(&passed_fd, CMSG_DATA(header), sizeof(passed_fd));
			if (passed_fd < 0)
				goto protocol_error;
		} else {
			goto protocol_error;
		}
	}
	if (!have_credentials || received.pid <= 0)
		goto access_error;
	if ((received_fd && passed_fd < 0) || (!received_fd && passed_fd >= 0))
		goto protocol_error;
	credentials->pid = received.pid;
	credentials->uid = received.uid;
	credentials->gid = received.gid;
	if (received_fd)
		*received_fd = passed_fd;
	return read_size;

protocol_error:
	close_all_received_fds(&message);
	return -EPROTO;
access_error:
	close_all_received_fds(&message);
	return -EACCES;
}

ssize_t membridge_v2_recv_packet(int fd, void *packet, size_t capacity,
				 int timeout_ms,
				 struct membridge_v2_peer_cred *credentials)
{
	return receive_packet(fd, packet, capacity, timeout_ms, credentials, NULL);
}

ssize_t membridge_v2_recv_packet_with_fd(
	int fd, void *packet, size_t capacity, int timeout_ms,
	struct membridge_v2_peer_cred *credentials, int *received_fd)
{
	if (!received_fd)
		return -EINVAL;
	return receive_packet(fd, packet, capacity, timeout_ms, credentials,
			      received_fd);
}

static int valid_status(int32_t status)
{
	return status <= 0 && status >= -MEMBRIDGE_V2_MAX_ERRNO;
}

int membridge_v2_send_status(int fd, uint16_t type, int32_t status,
			     pid_t pid,
			     const uint8_t nonce[MEMBRIDGE_V2_NONCE_SIZE])
{
	uint8_t packet[MEMBRIDGE_V2_STATUS_SIZE] = { 0 };

	if ((type != MEMBRIDGE_V2_EXEC_READY &&
	     type != MEMBRIDGE_V2_FINAL_READY) ||
	    !valid_status(status) || pid <= 0 || !nonce)
		return -EINVAL;
	membridge_store_be32(packet, MEMBRIDGE_V2_CONTROL_MAGIC);
	membridge_store_be16(packet + 4, MEMBRIDGE_V2_CONTROL_VERSION);
	membridge_store_be16(packet + 6, type);
	membridge_store_be32(packet + 8, (uint32_t)status);
	membridge_store_be32(packet + 12, (uint32_t)pid);
	memcpy(packet + 16, nonce, MEMBRIDGE_V2_NONCE_SIZE);
	return membridge_v2_send_packet(fd, packet, sizeof(packet));
}

int membridge_v2_receive_status(int fd, uint16_t expected_type,
				int timeout_ms, pid_t expected_pid,
				uid_t expected_uid, gid_t expected_gid,
				const uint8_t expected_nonce[MEMBRIDGE_V2_NONCE_SIZE],
				int32_t *status)
{
	struct membridge_v2_peer_cred credentials;
	uint8_t packet[MEMBRIDGE_V2_STATUS_SIZE];
	ssize_t read_size;
	int32_t decoded_status;

	if ((expected_type != MEMBRIDGE_V2_EXEC_READY &&
	     expected_type != MEMBRIDGE_V2_FINAL_READY) ||
	    expected_pid <= 0 || !expected_nonce || !status)
		return -EINVAL;
	read_size = membridge_v2_recv_packet(fd, packet, sizeof(packet),
					     timeout_ms, &credentials);
	if (read_size < 0)
		return (int)read_size;
	if (read_size != (ssize_t)sizeof(packet) ||
	    membridge_load_be32(packet) != MEMBRIDGE_V2_CONTROL_MAGIC ||
	    membridge_load_be16(packet + 4) != MEMBRIDGE_V2_CONTROL_VERSION ||
	    membridge_load_be16(packet + 6) != expected_type ||
	    membridge_load_be32(packet + 12) != (uint32_t)expected_pid ||
	    !membridge_v2_constant_time_equal(packet + 16, expected_nonce,
					      MEMBRIDGE_V2_NONCE_SIZE))
		return -EPROTO;
	if (!membridge_v2_peer_matches(&credentials, expected_pid, expected_uid,
				       expected_gid))
		return -EACCES;
	decoded_status = (int32_t)membridge_load_be32(packet + 8);
	if (!valid_status(decoded_status))
		return -EPROTO;
	*status = decoded_status;
	return 0;
}

void membridge_v2_encode_bootstrap(
	uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE],
	const struct membridge_v2_bootstrap *bootstrap)
{
	memset(packet, 0, MEMBRIDGE_V2_BOOTSTRAP_SIZE);
	membridge_store_be32(packet, MEMBRIDGE_V2_CONTROL_MAGIC);
	membridge_store_be16(packet + 4, MEMBRIDGE_V2_CONTROL_VERSION);
	membridge_store_be16(packet + 6, MEMBRIDGE_V2_BOOTSTRAP);
	membridge_store_be32(packet + 8, (uint32_t)bootstrap->worker_pid);
	membridge_store_be32(packet + 12, (uint32_t)bootstrap->gateway_uid);
	membridge_store_be32(packet + 16, (uint32_t)bootstrap->proxy_uid);
	membridge_store_be32(packet + 20, bootstrap->flags);
	membridge_store_be32(packet + 24, bootstrap->capabilities);
	membridge_store_be16(packet + 28, bootstrap->port);
	memcpy(packet + 32, bootstrap->nonce, MEMBRIDGE_V2_NONCE_SIZE);
	memcpy(packet + 48, bootstrap->token, MEMBRIDGE_TOKEN_SIZE);
}

int membridge_v2_decode_bootstrap(
	const uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE],
	struct membridge_v2_bootstrap *bootstrap)
{
	uint32_t capabilities;
	uint32_t gateway_uid;
	uint32_t flags;
	uint32_t proxy_uid;
	uint32_t worker_pid;

	if (!packet || !bootstrap)
		return -EINVAL;
	memset(bootstrap, 0, sizeof(*bootstrap));
	worker_pid = membridge_load_be32(packet + 8);
	gateway_uid = membridge_load_be32(packet + 12);
	proxy_uid = membridge_load_be32(packet + 16);
	flags = membridge_load_be32(packet + 20);
	capabilities = membridge_load_be32(packet + 24);
	if (membridge_load_be32(packet) != MEMBRIDGE_V2_CONTROL_MAGIC ||
	    membridge_load_be16(packet + 4) != MEMBRIDGE_V2_CONTROL_VERSION ||
	    membridge_load_be16(packet + 6) != MEMBRIDGE_V2_BOOTSTRAP ||
	    !worker_pid || worker_pid > INT32_MAX || !gateway_uid || !proxy_uid ||
	    gateway_uid == UINT32_MAX || proxy_uid == UINT32_MAX ||
	    (flags & ~MEMBRIDGE_V2_KNOWN_BOOTSTRAP_FLAGS) ||
	    !(flags & MEMBRIDGE_V2_FLAG_UNIX_LISTENER) ||
	    capabilities != MEMBRIDGE_V2_REQUIRED_CAPABILITIES ||
	    membridge_load_be16(packet + 28) != 0 ||
	    membridge_load_be16(packet + 30) != 0 ||
	    membridge_v2_bytes_are_zero(packet + 32, MEMBRIDGE_V2_NONCE_SIZE) ||
	    membridge_v2_bytes_are_zero(packet + 48, MEMBRIDGE_TOKEN_SIZE) ||
	    (gateway_uid == proxy_uid) !=
		!!(flags & MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST))
		return -EPROTO;
	bootstrap->worker_pid = (pid_t)worker_pid;
	bootstrap->gateway_uid = (uid_t)gateway_uid;
	bootstrap->proxy_uid = (uid_t)proxy_uid;
	bootstrap->flags = flags;
	bootstrap->capabilities = capabilities;
	bootstrap->port = 0;
	memcpy(bootstrap->nonce, packet + 32, MEMBRIDGE_V2_NONCE_SIZE);
	memcpy(bootstrap->token, packet + 48, MEMBRIDGE_TOKEN_SIZE);
	return 0;
}

void membridge_v2_encode_runtime_header(
	uint8_t packet[MEMBRIDGE_V2_RUNTIME_HEADER_SIZE], uint16_t type,
	uint32_t request_id, uint32_t payload_size, int32_t status)
{
	memset(packet, 0, MEMBRIDGE_V2_RUNTIME_HEADER_SIZE);
	membridge_store_be32(packet, MEMBRIDGE_V2_CONTROL_MAGIC);
	membridge_store_be16(packet + 4, MEMBRIDGE_V2_CONTROL_VERSION);
	membridge_store_be16(packet + 6, type);
	membridge_store_be32(packet + 8, request_id);
	membridge_store_be32(packet + 12, payload_size);
	membridge_store_be32(packet + 16, (uint32_t)status);
}

int membridge_v2_decode_runtime_header(
	const uint8_t *packet, size_t packet_size, uint16_t expected_type,
	struct membridge_v2_runtime_header *header)
{
	uint32_t maximum_payload;
	int32_t status;
	uint32_t payload_size;

	if (!packet || !header ||
	    (expected_type != MEMBRIDGE_V2_BATCH_REQUEST &&
	     expected_type != MEMBRIDGE_V2_BATCH_RESPONSE) ||
	    packet_size < MEMBRIDGE_V2_RUNTIME_HEADER_SIZE)
		return -EINVAL;
	maximum_payload = expected_type == MEMBRIDGE_V2_BATCH_REQUEST ?
		MEMBRIDGE_V2_BATCH_REQUEST_MAX_SIZE :
		MEMBRIDGE_V2_BATCH_RESPONSE_MAX_SIZE;
	payload_size = membridge_load_be32(packet + 12);
	status = (int32_t)membridge_load_be32(packet + 16);
	if (membridge_load_be32(packet) != MEMBRIDGE_V2_CONTROL_MAGIC ||
	    membridge_load_be16(packet + 4) != MEMBRIDGE_V2_CONTROL_VERSION ||
	    membridge_load_be16(packet + 6) != expected_type ||
	    !membridge_load_be32(packet + 8) || payload_size > maximum_payload ||
	    packet_size != MEMBRIDGE_V2_RUNTIME_HEADER_SIZE + payload_size ||
	    !valid_status(status) || membridge_load_be32(packet + 20) != 0 ||
	    (expected_type == MEMBRIDGE_V2_BATCH_REQUEST && status != 0) ||
	    (expected_type == MEMBRIDGE_V2_BATCH_RESPONSE && status != 0 &&
	     payload_size != 0))
		return -EPROTO;
	header->type = expected_type;
	header->request_id = membridge_load_be32(packet + 8);
	header->payload_size = payload_size;
	header->status = status;
	return 0;
}

int membridge_v2_set_cloexec(int fd, int enabled)
{
	int flags = fcntl(fd, F_GETFD);

	if (flags < 0)
		return -errno;
	if (enabled)
		flags |= FD_CLOEXEC;
	else
		flags &= ~FD_CLOEXEC;
	if (fcntl(fd, F_SETFD, flags) < 0)
		return -errno;
	return 0;
}

#ifdef MEMBRIDGE_V2_TESTING
int membridge_v2_validate_trusted_path(const char *path)
{
	char component[NAME_MAX + 1];
	const char *cursor;
	const char *separator;
	const size_t root_size = strlen(MEMBRIDGE_V2_TRUSTED_ROOT);
	int directory_fd;
	int result = 0;

	if (!path || strncmp(path, MEMBRIDGE_V2_TRUSTED_ROOT, root_size) ||
	    path[root_size] != '/' || !path[root_size + 1] ||
	    path[strlen(path) - 1] == '/' || strstr(path, "//") ||
	    strstr(path, "/./") || strstr(path, "/../") ||
	    !strcmp(path + strlen(path) - 2, "/.") ||
	    (strlen(path) >= 3 && !strcmp(path + strlen(path) - 3, "/..")))
		return -EINVAL;
	directory_fd = open(MEMBRIDGE_V2_TRUSTED_ROOT,
			    O_PATH | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	if (directory_fd < 0)
		return -errno;
	{
		struct stat root_status;

		if (fstat(directory_fd, &root_status) < 0) {
			result = -errno;
			close(directory_fd);
			return result;
		}
		if (!S_ISDIR(root_status.st_mode) || root_status.st_uid != 0 ||
		    (root_status.st_mode & 022)) {
			close(directory_fd);
			return -EPERM;
		}
	}
	cursor = path + root_size + 1;
	while ((separator = strchr(cursor, '/')) != NULL) {
		struct stat status;
		size_t length = (size_t)(separator - cursor);
		int next_fd;

		if (!length || length > NAME_MAX) {
			result = -ENAMETOOLONG;
			break;
		}
		memcpy(component, cursor, length);
		component[length] = '\0';
		next_fd = openat(directory_fd, component,
				 O_PATH | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
		if (next_fd < 0) {
			result = -errno;
			break;
		}
		if (fstat(next_fd, &status) < 0) {
			result = -errno;
			close(next_fd);
			break;
		}
		if (!S_ISDIR(status.st_mode) || status.st_uid != 0 ||
		    (status.st_mode & 022)) {
			result = -EPERM;
			close(next_fd);
			break;
		}
		close(directory_fd);
		directory_fd = next_fd;
		cursor = separator + 1;
	}
	close(directory_fd);
	return result;
}
#endif

static int fd_is_listed(int fd, const int *fds, size_t count)
{
	size_t index;

	for (index = 0; index < count; index++)
		if (fds[index] == fd)
			return 1;
	return 0;
}

static int verify_null_fd(int fd, int expect_cloexec)
{
	struct stat status;
	int fd_flags;
	int open_flags;

	fd_flags = fcntl(fd, F_GETFD);
	if (fd_flags < 0)
		return -errno;
	if (!!(fd_flags & FD_CLOEXEC) != !!expect_cloexec)
		return -EPERM;
	open_flags = fcntl(fd, F_GETFL);
	if (open_flags < 0)
		return -errno;
	if ((open_flags & O_ACCMODE) != O_RDWR)
		return -EPERM;
	if (fstat(fd, &status) < 0)
		return -errno;
	if (!S_ISCHR(status.st_mode) || status.st_rdev != makedev(1, 3))
		return -EPERM;
	return 0;
}

int membridge_v2_prepare_null_stdio(void)
{
	int null_fd;
	int source_fd;
	int fd;
	int ret;

	null_fd = open("/dev/null", O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (null_fd < 0)
		return -errno;
	ret = verify_null_fd(null_fd, 1);
	if (ret)
		goto out;
	source_fd = null_fd;
	if (source_fd <= STDERR_FILENO) {
		source_fd = fcntl(null_fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 2);
		if (source_fd < 0) {
			ret = -errno;
			goto out;
		}
	}
	for (fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++) {
		if (dup3(source_fd, fd, 0) < 0) {
			ret = -errno;
			break;
		}
	}
	if (source_fd != null_fd)
		close(source_fd);
out:
	if (null_fd > STDERR_FILENO)
		close(null_fd);
	return ret;
}

int membridge_v2_verify_null_stdio(int expect_cloexec)
{
	int fd;
	int ret;

	for (fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++) {
		ret = verify_null_fd(fd, expect_cloexec);
		if (ret)
			return ret;
	}
	return 0;
}

int membridge_v2_harden_null_stdio(void)
{
	int fd;
	int ret = membridge_v2_verify_null_stdio(0);

	if (ret)
		return ret;
	for (fd = STDIN_FILENO; fd <= STDERR_FILENO; fd++) {
		ret = membridge_v2_set_cloexec(fd, 1);
		if (ret)
			return ret;
	}
	return membridge_v2_verify_null_stdio(1);
}

int membridge_v2_prepare_gateway_exec_fds(int control_fd)
{
	const int kept_fds[] = {
		STDIN_FILENO,
		STDOUT_FILENO,
		STDERR_FILENO,
		MEMBRIDGE_V2_GATEWAY_CONTROL_FD,
	};
	int ret;

	if (control_fd < 0)
		return -EINVAL;
	if (control_fd != MEMBRIDGE_V2_GATEWAY_CONTROL_FD) {
		if (dup3(control_fd, MEMBRIDGE_V2_GATEWAY_CONTROL_FD, 0) < 0)
			return -errno;
		close(control_fd);
	}
	ret = membridge_v2_prepare_null_stdio();
	if (!ret)
		ret = membridge_v2_set_cloexec(
			MEMBRIDGE_V2_GATEWAY_CONTROL_FD, 0);
	if (!ret)
		ret = membridge_v2_close_fds_except(
			kept_fds, sizeof(kept_fds) / sizeof(kept_fds[0]));
	return ret;
}

static int validate_fd_list(const int *fds, size_t count)
{
	size_t index;

	if (count && !fds)
		return -EINVAL;
	for (index = 0; index < count; index++) {
		size_t previous;

		if (fds[index] < 0)
			return -EINVAL;
		if (fcntl(fds[index], F_GETFD) < 0)
			return -errno;
		for (previous = 0; previous < index; previous++)
			if (fds[previous] == fds[index])
				return -EINVAL;
	}
	return 0;
}

static int parse_fd_name(const char *name, int *fd)
{
	char *end;
	long value;

	if (!name || !*name)
		return -1;
	errno = 0;
	value = strtol(name, &end, 10);
	if (errno || *end || value < 0 || value > INT_MAX)
		return -1;
	*fd = (int)value;
	return 0;
}

int membridge_v2_close_fds_except(const int *kept_fds, size_t kept_count)
{
	struct dirent *entry;
	DIR *directory;
	int directory_fd;
	int result = 0;
	int ret;

	ret = validate_fd_list(kept_fds, kept_count);
	if (ret)
		return ret;
	directory = opendir("/proc/self/fd");
	if (!directory)
		return -errno;
	directory_fd = dirfd(directory);
	errno = 0;
	while ((entry = readdir(directory)) != NULL) {
		int fd;

		if (parse_fd_name(entry->d_name, &fd) || fd == directory_fd ||
		    fd_is_listed(fd, kept_fds, kept_count))
			continue;
		if (close(fd) < 0 && errno != EBADF && !result)
			result = -errno;
		errno = 0;
	}
	if (errno && !result)
		result = -errno;
	if (closedir(directory) < 0 && !result)
		result = -errno;
	return result;
}

int membridge_v2_verify_only_fds(const int *allowed_fds,
				 size_t allowed_count)
{
	struct dirent *entry;
	DIR *directory;
	int directory_fd;
	int result = 0;
	int ret;
	size_t index;

	ret = validate_fd_list(allowed_fds, allowed_count);
	if (ret)
		return ret;
	for (index = 0; index < allowed_count; index++)
		if (fcntl(allowed_fds[index], F_GETFD) < 0)
			return -errno;
	directory = opendir("/proc/self/fd");
	if (!directory)
		return -errno;
	directory_fd = dirfd(directory);
	errno = 0;
	while ((entry = readdir(directory)) != NULL) {
		int fd;

		if (parse_fd_name(entry->d_name, &fd) || fd == directory_fd)
			continue;
		if (!fd_is_listed(fd, allowed_fds, allowed_count)) {
			result = -EBUSY;
			break;
		}
		errno = 0;
	}
	if (!result && errno)
		result = -errno;
	if (closedir(directory) < 0 && !result)
		result = -errno;
	return result;
}

int membridge_v2_validate_seqpacket_fd(int fd)
{
	struct sockaddr_storage address;
	socklen_t address_size = sizeof(address);
	int enabled;
	int fd_flags;
	int socket_type;
	socklen_t option_size;

	fd_flags = fcntl(fd, F_GETFD);
	if (fd_flags < 0)
		return -errno;
	if (!(fd_flags & FD_CLOEXEC))
		return -EPERM;
	option_size = sizeof(socket_type);
	if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &socket_type, &option_size) < 0)
		return -errno;
	if (option_size != sizeof(socket_type) || socket_type != SOCK_SEQPACKET)
		return -ENOTSOCK;
	option_size = sizeof(enabled);
	if (getsockopt(fd, SOL_SOCKET, SO_PASSCRED, &enabled, &option_size) < 0)
		return -errno;
	if (option_size != sizeof(enabled) || !enabled)
		return -EACCES;
	if (getpeername(fd, (struct sockaddr *)&address, &address_size) < 0)
		return -errno;
	if (address.ss_family != AF_UNIX)
		return -EAFNOSUPPORT;
	return 0;
}

static int path_is_normalized_absolute(const char *path, size_t capacity)
{
	size_t length;

	if (!path || path[0] != '/')
		return 0;
	length = strlen(path);
	if (length < 2 || length >= capacity || path[length - 1] == '/' ||
	    strstr(path, "//") || strstr(path, "/./") || strstr(path, "/../") ||
	    !strcmp(path + length - 2, "/.") ||
	    (length >= 3 && !strcmp(path + length - 3, "/..")))
		return 0;
	return 1;
}

static int validate_root_parent(const char *path)
{
	char parent[sizeof(((struct sockaddr_un *)0)->sun_path)];
	const char *separator;
	struct stat status;
	size_t length;

	if (!path_is_normalized_absolute(path, sizeof(parent)))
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

int membridge_v2_validate_listener_fd(int fd, const char *expected_path,
				      uid_t expected_owner, gid_t expected_group,
				      mode_t expected_mode, int expected_accepting)
{
	struct sockaddr_un address;
	socklen_t address_size = sizeof(address);
	struct stat status;
	int accepting;
	int fd_flags;
	int socket_type;
	socklen_t option_size;
	int ret;

	if (!path_is_normalized_absolute(expected_path,
					 sizeof(address.sun_path)) ||
	    !expected_owner || !expected_group ||
	    (expected_mode & ~0777) ||
	    (expected_accepting != 0 && expected_accepting != 1))
		return -EINVAL;
	ret = validate_root_parent(expected_path);
	if (ret)
		return ret;
	fd_flags = fcntl(fd, F_GETFD);
	if (fd_flags < 0)
		return -errno;
	if (!(fd_flags & FD_CLOEXEC))
		return -EPERM;
	option_size = sizeof(socket_type);
	if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &socket_type, &option_size) < 0)
		return -errno;
	if (option_size != sizeof(socket_type) || socket_type != SOCK_STREAM)
		return -ENOTSOCK;
	option_size = sizeof(accepting);
	if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &accepting,
		       &option_size) < 0)
		return -errno;
	if (option_size != sizeof(accepting) ||
	    !!accepting != !!expected_accepting)
		return -EINVAL;
	memset(&address, 0, sizeof(address));
	if (getsockname(fd, (struct sockaddr *)&address, &address_size) < 0)
		return -errno;
	if (address.sun_family != AF_UNIX || address.sun_path[0] != '/' ||
	    strnlen(address.sun_path, sizeof(address.sun_path)) >=
		    sizeof(address.sun_path) ||
	    strcmp(address.sun_path, expected_path))
		return -EAFNOSUPPORT;
	if (lstat(expected_path, &status) < 0)
		return -errno;
	if (!S_ISSOCK(status.st_mode) || status.st_uid != expected_owner ||
	    status.st_gid != expected_group ||
	    (status.st_mode & 0777) != expected_mode)
		return -EPERM;
	return 0;
}

static int socket_name_is_valid(const char *name)
{
	size_t index;
	size_t length;

	if (!name || !*name)
		return 0;
	length = strlen(name);
	if (length > NAME_MAX)
		return 0;
	for (index = 0; index < length; index++) {
		unsigned char value = (unsigned char)name[index];

		if ((value >= 'a' && value <= 'z') ||
		    (value >= 'A' && value <= 'Z') ||
		    (value >= '0' && value <= '9') || value == '_' ||
		    value == '-' || value == '.')
			continue;
		return 0;
	}
	return 1;
}

int membridge_v2_adopt_init_socket(const char *socket_name,
				   const char *expected_path,
				   uid_t expected_owner, gid_t expected_group,
				   mode_t expected_mode, int *listener_fd)
{
	char environment_name[NAME_MAX + sizeof("ANDROID_SOCKET_")];
	const char *environment_value;
	int fd = -1;
	int ret;

	if (!listener_fd || !socket_name_is_valid(socket_name) ||
	    snprintf(environment_name, sizeof(environment_name),
		     "ANDROID_SOCKET_%s", socket_name) >=
		    (int)sizeof(environment_name))
		return -EINVAL;
	*listener_fd = -1;
	environment_value = getenv(environment_name);
	if (!environment_value)
		return -ENOENT;
	ret = membridge_v2_parse_fd(environment_value, &fd) ? -EINVAL : 0;
	if (unsetenv(environment_name) < 0 && !ret)
		ret = -errno;
	if (!ret && fd <= STDERR_FILENO)
		ret = -EPERM;
	if (!ret)
		ret = membridge_v2_set_cloexec(fd, 1);
	if (!ret)
		ret = membridge_v2_validate_listener_fd(
			fd, expected_path, expected_owner, expected_group,
			expected_mode, 0);
	if (ret) {
		if (fd > STDERR_FILENO)
			close(fd);
		return ret;
	}
	*listener_fd = fd;
	return 0;
}

int membridge_v2_activate_listener(int fd, const char *expected_path,
				   uid_t expected_owner, gid_t expected_group,
				   mode_t expected_mode)
{
	int ret = membridge_v2_validate_listener_fd(
		fd, expected_path, expected_owner, expected_group, expected_mode, 0);

	if (ret)
		return ret;
	if (listen(fd, 4) < 0)
		return -errno;
	return membridge_v2_validate_listener_fd(
		fd, expected_path, expected_owner, expected_group, expected_mode, 1);
}

static int read_small_file(const char *path, char *buffer, size_t capacity)
{
	size_t done = 0;
	int fd;

	if (!path || !buffer || capacity < 2)
		return -EINVAL;
	memset(buffer, 0, capacity);
	fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	while (done < capacity - 1) {
		ssize_t read_size = read(fd, buffer + done, capacity - 1 - done);

		if (read_size < 0) {
			int ret;

			if (errno == EINTR)
				continue;
			ret = -errno;
			close(fd);
			return ret;
		}
		if (!read_size)
			break;
		done += (size_t)read_size;
	}
	if (done == capacity - 1) {
		char extra;
		ssize_t read_size;

		do {
			read_size = read(fd, &extra, 1);
		} while (read_size < 0 && errno == EINTR);
		if (read_size != 0) {
			int ret = read_size < 0 ? -errno : -EFBIG;

			close(fd);
			return ret;
		}
	}
	if (close(fd) < 0)
		return -errno;
	if (!done)
		return -ENODATA;
	buffer[done] = '\0';
	while (done > 0 &&
	       (buffer[done - 1] == '\n' || buffer[done - 1] == '\0'))
		buffer[--done] = '\0';
	return 0;
}

static int selinux_is_enforcing(void)
{
	char enforce[8];
	int ret;

	ret = read_small_file("/sys/fs/selinux/enforce", enforce,
			      sizeof(enforce));
	if (ret)
		return ret;
	return !strcmp(enforce, "1") ? 0 : -EPERM;
}

int membridge_v2_validate_selinux(const char *expected_domain,
				  int allow_unconfined_test)
{
	char domain[128];
	int ret;

	if (!expected_domain || !*expected_domain)
		return -EINVAL;
	if (allow_unconfined_test) {
#ifdef MEMBRIDGE_V2_TESTING
		return 0;
#else
		return -EPERM;
#endif
	}
	ret = selinux_is_enforcing();
	if (ret)
		return ret;
	ret = read_small_file("/proc/self/attr/current", domain, sizeof(domain));
	if (ret)
		return ret;
	return !strcmp(domain, expected_domain) ? 0 : -EACCES;
}

static const char *find_status_field(const char *status, const char *name)
{
	size_t name_size = strlen(name);
	const char *cursor = status;

	while (cursor && *cursor) {
		if (!strncmp(cursor, name, name_size) && cursor[name_size] == ':')
			return cursor + name_size + 1;
		cursor = strchr(cursor, '\n');
		if (cursor)
			cursor++;
	}
	return NULL;
}

static int only_space_to_eol(const char *cursor)
{
	while (*cursor && *cursor != '\n') {
		if (*cursor != ' ' && *cursor != '\t' && *cursor != '\r')
			return 0;
		cursor++;
	}
	return 1;
}

static int parse_four_ids(const char *cursor, unsigned long expected)
{
	unsigned int index;

	for (index = 0; index < 4; index++) {
		char *end;
		unsigned long parsed;

		while (*cursor == ' ' || *cursor == '\t')
			cursor++;
		errno = 0;
		parsed = strtoul(cursor, &end, 10);
		if (errno || end == cursor || parsed != expected)
			return 0;
		cursor = end;
	}
	return only_space_to_eol(cursor);
}

static int parse_zero_hex(const char *cursor)
{
	char *end;
	unsigned long long parsed;

	while (*cursor == ' ' || *cursor == '\t')
		cursor++;
	errno = 0;
	parsed = strtoull(cursor, &end, 16);
	return !errno && end != cursor && parsed == 0 && only_space_to_eol(end);
}

static int parse_expected_hex(const char *cursor, uint64_t expected)
{
	char *end;
	unsigned long long parsed;

	while (*cursor == ' ' || *cursor == '\t')
		cursor++;
	errno = 0;
	parsed = strtoull(cursor, &end, 16);
	return !errno && end != cursor && parsed == expected &&
	       only_space_to_eol(end);
}

int membridge_v2_validate_process_status_text(const char *status,
					      uid_t expected_uid,
					      gid_t expected_gid)
{
	const char *capabilities[] = {
		"CapInh", "CapPrm", "CapEff", "CapBnd", "CapAmb",
	};
	const char *cursor;
	size_t index;

	if (!status || !expected_uid || !expected_gid)
		return -EINVAL;
	cursor = find_status_field(status, "Uid");
	if (!cursor || !parse_four_ids(cursor, expected_uid))
		return -EPERM;
	cursor = find_status_field(status, "Gid");
	if (!cursor || !parse_four_ids(cursor, expected_gid))
		return -EPERM;
	cursor = find_status_field(status, "Groups");
	if (!cursor || !only_space_to_eol(cursor))
		return -EPERM;
	for (index = 0;
	     index < sizeof(capabilities) / sizeof(capabilities[0]); index++) {
		cursor = find_status_field(status, capabilities[index]);
		if (!cursor || !parse_zero_hex(cursor))
			return -EPERM;
	}
	cursor = find_status_field(status, "NoNewPrivs");
	if (!cursor)
		return -EPROTO;
	while (*cursor == ' ' || *cursor == '\t')
		cursor++;
	if (*cursor != '1' || !only_space_to_eol(cursor + 1))
		return -EPERM;
	return 0;
}

int membridge_v2_validate_worker_capability_status_text(const char *status)
{
	const uint64_t expected = (UINT64_C(1) << CAP_KILL) |
				  (UINT64_C(1) << CAP_SYS_PTRACE);
	const char *cursor;

	if (!status)
		return -EINVAL;
	cursor = find_status_field(status, "CapInh");
	if (!cursor || !parse_zero_hex(cursor))
		return -EPERM;
	cursor = find_status_field(status, "CapPrm");
	if (!cursor || !parse_expected_hex(cursor, expected))
		return -EPERM;
	cursor = find_status_field(status, "CapEff");
	if (!cursor || !parse_expected_hex(cursor, expected))
		return -EPERM;
	cursor = find_status_field(status, "CapBnd");
	if (!cursor || !parse_expected_hex(cursor, expected))
		return -EPERM;
	cursor = find_status_field(status, "CapAmb");
	if (!cursor || !parse_zero_hex(cursor))
		return -EPERM;
	cursor = find_status_field(status, "NoNewPrivs");
	if (!cursor)
		return -EPROTO;
	while (*cursor == ' ' || *cursor == '\t')
		cursor++;
	return *cursor == '1' && only_space_to_eol(cursor + 1) ? 0 : -EPERM;
}

static int clear_inheritable_capabilities(void)
{
	struct __user_cap_header_struct header = {
		.version = _LINUX_CAPABILITY_VERSION_3,
		.pid = 0,
	};
	struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];
	size_t index;

	memset(data, 0, sizeof(data));
	if (syscall(SYS_capget, &header, data) < 0)
		return -errno;
	for (index = 0; index < _LINUX_CAPABILITY_U32S_3; index++)
		data[index].inheritable = 0;
	if (syscall(SYS_capset, &header, data) < 0)
		return -errno;
	return 0;
}

static int drop_capability_bounding_set(uint64_t kept_capabilities)
{
	char text[32];
	char *end;
	unsigned long last;
	unsigned long capability;
	int ret;

	ret = read_small_file("/proc/sys/kernel/cap_last_cap", text,
			      sizeof(text));
	if (ret)
		return ret;
	errno = 0;
	last = strtoul(text, &end, 10);
	if (errno || end == text || *end || last > 63)
		return -EPROTO;
	for (capability = 0; capability <= last; capability++) {
		if (kept_capabilities & (UINT64_C(1) << capability))
			continue;
		if (prctl(PR_CAPBSET_DROP, capability, 0, 0, 0) < 0)
			return -errno;
	}
	return 0;
}

static int set_capability_mask(uint64_t capabilities)
{
	struct __user_cap_header_struct header = {
		.version = _LINUX_CAPABILITY_VERSION_3,
		.pid = 0,
	};
	struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3];
	size_t index;

	memset(data, 0, sizeof(data));
	for (index = 0; index < _LINUX_CAPABILITY_U32S_3; index++) {
		uint32_t word = (uint32_t)(capabilities >> (index * 32U));

		data[index].permitted = word;
		data[index].effective = word;
	}
	if (syscall(SYS_capset, &header, data) < 0)
		return -errno;
	return 0;
}

int membridge_v2_restrict_worker_capabilities(void)
{
	const uint64_t kept = (UINT64_C(1) << CAP_KILL) |
			      (UINT64_C(1) << CAP_SYS_PTRACE);
	char status[16384];
	int ret;

	if (getuid() != 0 || geteuid() != 0)
		return -EPERM;
#ifdef PR_CAP_AMBIENT
	if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0) < 0)
		return -errno;
#endif
	ret = clear_inheritable_capabilities();
	if (ret)
		return ret;
	ret = drop_capability_bounding_set(kept);
	if (ret)
		return ret;
	ret = set_capability_mask(kept);
	if (ret)
		return ret;
	ret = read_small_file("/proc/self/status", status, sizeof(status));
	if (ret)
		return ret;
	return membridge_v2_validate_worker_capability_status_text(status);
}

int membridge_v2_drop_gateway_privileges(uid_t expected_uid,
					 pid_t worker_pid)
{
	struct rlimit core_limit = {
		.rlim_cur = 0,
		.rlim_max = 0,
	};
	struct rlimit file_limit = {
		.rlim_cur = 64,
		.rlim_max = 64,
	};
	int ret;

	if (!expected_uid || worker_pid <= 0 || getuid() != 0 || geteuid() != 0)
		return -EPERM;
	if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) < 0)
		return -errno;
	if (getppid() != worker_pid)
		return -ECHILD;
	if (setrlimit(RLIMIT_CORE, &core_limit) < 0 ||
	    setrlimit(RLIMIT_NOFILE, &file_limit) < 0 ||
	    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
		return -errno;
#ifdef PR_CAP_AMBIENT
	if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0) < 0)
		return -errno;
#endif
	ret = clear_inheritable_capabilities();
	if (ret)
		return ret;
	ret = drop_capability_bounding_set(0);
	if (ret)
		return ret;
	if (setgroups(0, NULL) < 0 ||
	    setresgid(expected_uid, expected_uid, expected_uid) < 0 ||
	    setresuid(expected_uid, expected_uid, expected_uid) < 0)
		return -errno;
	/* Changing credentials clears PDEATHSIG, so install it again. */
	if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0) < 0 ||
	    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
	    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) < 0)
		return -errno;
	if (getppid() != worker_pid)
		return -ECHILD;
	return membridge_v2_verify_privilege_drop(expected_uid, worker_pid);
}

int membridge_v2_verify_privilege_drop(uid_t expected_uid,
				       pid_t worker_pid)
{
	char status[16384];
	uid_t real_uid;
	uid_t effective_uid;
	uid_t saved_uid;
	gid_t real_gid;
	gid_t effective_gid;
	gid_t saved_gid;
	int parent_signal = 0;
	int ret;

	if (!expected_uid || worker_pid <= 0)
		return -EINVAL;
	if (getresuid(&real_uid, &effective_uid, &saved_uid) < 0 ||
	    getresgid(&real_gid, &effective_gid, &saved_gid) < 0)
		return -errno;
	if (real_uid != expected_uid || effective_uid != expected_uid ||
	    saved_uid != expected_uid || real_gid != expected_uid ||
	    effective_gid != expected_uid || saved_gid != expected_uid ||
	    (uid_t)setfsuid((uid_t)-1) != expected_uid ||
	    (gid_t)setfsgid((gid_t)-1) != expected_uid)
		return -EPERM;
	ret = getgroups(0, NULL);
	if (ret < 0)
		return -errno;
	if (ret)
		return -EPERM;
	if (prctl(PR_GET_PDEATHSIG, &parent_signal, 0, 0, 0) < 0)
		return -errno;
	if (parent_signal != SIGKILL || getppid() != worker_pid ||
	    prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 0 ||
	    prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1)
		return -EPERM;
	ret = read_small_file("/proc/self/status", status, sizeof(status));
	if (ret)
		return ret;
	return membridge_v2_validate_process_status_text(status, expected_uid,
						  expected_uid);
}

int membridge_v2_verify_peer_process(pid_t pid, uid_t expected_uid,
				     gid_t expected_gid,
				     const char *expected_domain,
				     int allow_unconfined_test)
{
	char path[64];
	char status[16384];
	char domain[128];
	int ret;

	if (pid <= 0 || !expected_uid || !expected_gid || !expected_domain)
		return -EINVAL;
	if (allow_unconfined_test) {
#ifndef MEMBRIDGE_V2_TESTING
		return -EPERM;
#endif
	} else {
		ret = selinux_is_enforcing();
		if (ret)
			return ret;
		if (snprintf(path, sizeof(path), "/proc/%d/attr/current", (int)pid) >=
		    (int)sizeof(path))
			return -ENAMETOOLONG;
		ret = read_small_file(path, domain, sizeof(domain));
		if (ret)
			return ret;
		if (strcmp(domain, expected_domain))
			return -EACCES;
	}
	if (snprintf(path, sizeof(path), "/proc/%d/status", (int)pid) >=
	    (int)sizeof(path))
		return -ENAMETOOLONG;
	ret = read_small_file(path, status, sizeof(status));
	if (ret)
		return ret;
	return membridge_v2_validate_process_status_text(status, expected_uid,
						  expected_gid);
}

static int parse_unsigned(const char *text, unsigned long maximum,
			  unsigned long *value)
{
	char *end;
	unsigned long parsed;

	if (!text || !*text)
		return -1;
	errno = 0;
	parsed = strtoul(text, &end, 10);
	if (errno || end == text || *end || parsed > maximum)
		return -1;
	*value = parsed;
	return 0;
}

int membridge_v2_parse_fd(const char *text, int *value)
{
	unsigned long parsed;

	if (!value || parse_unsigned(text, INT_MAX, &parsed) || parsed < 3)
		return -1;
	*value = (int)parsed;
	return 0;
}

int membridge_v2_parse_uid(const char *text, uid_t *value)
{
	unsigned long parsed;

	if (!value || parse_unsigned(text, UINT_MAX - 1UL, &parsed) || !parsed)
		return -1;
	*value = (uid_t)parsed;
	return 0;
}

int membridge_v2_parse_pid(const char *text, pid_t *value)
{
	unsigned long parsed;

	if (!value || parse_unsigned(text, INT32_MAX, &parsed) || !parsed)
		return -1;
	*value = (pid_t)parsed;
	return 0;
}
