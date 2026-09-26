// SPDX-License-Identifier: GPL-2.0+ WITH Linux-syscall-note

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uhid.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "uhidbridge_protocol.h"

#define SOCKET_PATH_DEFAULT "/dev/socket/uhidbridge"
#define MAX_CONTACTS 10U
#define MAX_COORDINATE 4095U
#define VIRTUAL_VENDOR 0xF000U
#define VIRTUAL_PRODUCT 0x0001U
#define PROXY_UID_DEFAULT 2919U
#define INIT_SOCKET_ENV "ANDROID_SOCKET_uhidbridge"

struct contact {
	uint8_t active;
	uint8_t id;
	uint16_t x;
	uint16_t y;
};

/* One report ID, ten fixed contact collections, and Contact Count. */
static const uint8_t touch_report_descriptor[] = {
	0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x01,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x22, 0xa1, 0x02,
	0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x32, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02,
	0x75, 0x06, 0x95, 0x01, 0x81, 0x03,
	0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x25, 0xff, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
	0x16, 0x00, 0x00, 0x26, 0xff, 0x0f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
	0xc0,
	0x09, 0x54, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
	0x09, 0x55, 0x15, 0x00, 0x25, 0x0a, 0x75, 0x08, 0x95, 0x01, 0xb1, 0x02,
	0xc0
};

struct bridge_state {
	int uhid_fd;
	int client_fd;
	int created;
	struct contact contacts[MAX_CONTACTS];
};

static int write_uhid_event(int fd, const struct uhid_event *event)
{
	ssize_t n;
	do {
		n = write(fd, event, sizeof(*event));
	} while (n < 0 && errno == EINTR);
	return n == (ssize_t)sizeof(*event) ? 0 : -1;
}

static int send_reply(int fd, uint16_t command, uint32_t request,
	int32_t status, const uint8_t *payload, uint32_t length)
{
	uint8_t frame[UHIDBRIDGE_HEADER_SIZE + UHIDBRIDGE_MAX_PAYLOAD];
	size_t offset = 0;
	if (length > UHIDBRIDGE_MAX_PAYLOAD)
		return -1;
	memcpy(frame, UHIDBRIDGE_MAGIC, 4);
	uhidbridge_store_be16(frame + 4, UHIDBRIDGE_VERSION);
	uhidbridge_store_be16(frame + 6, command);
	uhidbridge_store_be32(frame + 8, request);
	uhidbridge_store_be32(frame + 12, length);
	uhidbridge_store_be32(frame + 16, (uint32_t)status);
	if (length && payload)
		memcpy(frame + UHIDBRIDGE_HEADER_SIZE, payload, length);
	while (offset < UHIDBRIDGE_HEADER_SIZE + length) {
		ssize_t n = send(fd, frame + offset,
			UHIDBRIDGE_HEADER_SIZE + length - offset, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		offset += (size_t)n;
	}
	return 0;
}

static int create_device(struct bridge_state *state)
{
	struct uhid_event event = {0};
	if (state->created)
		return -EALREADY;
	event.type = UHID_CREATE2;
	memcpy(event.u.create2.name, "Neno UHID Touchscreen", 21);
	memcpy(event.u.create2.phys, "uhidbridge/virtual", 19);
	memcpy(event.u.create2.uniq, "neno-uhid-touch-1", 17);
	event.u.create2.rd_size = sizeof(touch_report_descriptor);
	event.u.create2.bus = BUS_USB;
	event.u.create2.vendor = VIRTUAL_VENDOR;
	event.u.create2.product = VIRTUAL_PRODUCT;
	event.u.create2.version = 1;
	memcpy(event.u.create2.rd_data, touch_report_descriptor,
	       sizeof(touch_report_descriptor));
	if (write_uhid_event(state->uhid_fd, &event) < 0)
		return -errno;
	memset(state->contacts, 0, sizeof(state->contacts));
	state->created = 1;
	fprintf(stderr, "uhidbridge: created visible touchscreen (%zu-byte descriptor)\n",
		sizeof(touch_report_descriptor));
	return 0;
}

static void destroy_device(struct bridge_state *state)
{
	struct uhid_event event = {0};
	if (!state->created)
		return;
	event.type = UHID_DESTROY;
	(void)write_uhid_event(state->uhid_fd, &event);
	state->created = 0;
	fprintf(stderr, "uhidbridge: destroyed touchscreen\n");
}

static int send_touch_report(struct bridge_state *state)
{
	uint8_t report[1 + MAX_CONTACTS * 6 + 1] = {1, 0};
	struct uhid_event event = {0};
	unsigned int count = 0;
	if (!state->created)
		return -ENODEV;
	for (unsigned int i = 0; i < MAX_CONTACTS; ++i) {
		uint8_t *p = report + 1 + i * 6;
		p[0] = state->contacts[i].active ? 0x03 : 0x00;
		p[1] = state->contacts[i].id;
		p[2] = (uint8_t)state->contacts[i].x;
		p[3] = (uint8_t)(state->contacts[i].x >> 8);
		p[4] = (uint8_t)state->contacts[i].y;
		p[5] = (uint8_t)(state->contacts[i].y >> 8);
		if (state->contacts[i].active)
			++count;
	}
	report[1 + MAX_CONTACTS * 6] = (uint8_t)count;
	event.type = UHID_INPUT2;
	event.u.input2.size = sizeof(report);
	memcpy(event.u.input2.data, report, sizeof(report));
	return write_uhid_event(state->uhid_fd, &event) < 0 ? -errno : 0;
}

static int apply_touch(struct bridge_state *state, const uint8_t *payload)
{
	uint8_t action = payload[0];
	uint8_t id = payload[1];
	uint16_t x = uhidbridge_load_be16(payload + 2);
	uint16_t y = uhidbridge_load_be16(payload + 4);
	struct contact *contact;
	if (id >= MAX_CONTACTS || x > MAX_COORDINATE || y > MAX_COORDINATE)
		return -EINVAL;
	contact = &state->contacts[id];
	if (action == UHIDBRIDGE_TOUCH_DOWN) {
		if (contact->active)
			return -EALREADY;
		contact->active = 1;
	} else if (action == UHIDBRIDGE_TOUCH_MOVE) {
		if (!contact->active)
			return -ENOENT;
	} else if (action == UHIDBRIDGE_TOUCH_UP) {
		if (!contact->active)
			return -ENOENT;
		contact->active = 0;
	} else {
		return -EINVAL;
	}
	contact->id = id;
	contact->x = x;
	contact->y = y;
	return send_touch_report(state);
}

static int process_frame(struct bridge_state *state, const uint8_t *frame,
	size_t frame_size)
{
	uint16_t command;
	uint32_t request, length;
	if (frame_size < UHIDBRIDGE_HEADER_SIZE ||
	    memcmp(frame, UHIDBRIDGE_MAGIC, 4) != 0 ||
	    uhidbridge_load_be16(frame + 4) != UHIDBRIDGE_VERSION)
		return -EPROTO;
	command = uhidbridge_load_be16(frame + 6);
	request = uhidbridge_load_be32(frame + 8);
	length = uhidbridge_load_be32(frame + 12);
	if (length > UHIDBRIDGE_MAX_PAYLOAD || frame_size != UHIDBRIDGE_HEADER_SIZE + length)
		return -EMSGSIZE;
	if (uhidbridge_load_be32(frame + 16) != 0)
		return -EPROTO;
	if (command == UHIDBRIDGE_CMD_INFO) {
		uint8_t info[UHIDBRIDGE_INFO_SIZE] = {0};
		uhidbridge_store_be16(info, 1);
		uhidbridge_store_be16(info + 2, MAX_CONTACTS);
		uhidbridge_store_be16(info + 4, MAX_COORDINATE);
		uhidbridge_store_be16(info + 6, MAX_COORDINATE);
		uhidbridge_store_be32(info + 8, VIRTUAL_VENDOR);
		uhidbridge_store_be32(info + 12, VIRTUAL_PRODUCT);
		memcpy(info + 16, "Neno UHID Touchscreen", 21);
		info[78] = state->created ? 1 : 0;
		return send_reply(state->client_fd, command, request, 0, info, sizeof(info));
	}
	if (command == UHIDBRIDGE_CMD_CREATE && length == 0) {
		int status = create_device(state);
		return send_reply(state->client_fd, command, request, status, NULL, 0);
	}
	if (command == UHIDBRIDGE_CMD_TOUCH && length == UHIDBRIDGE_TOUCH_SIZE) {
		int status = apply_touch(state, frame + UHIDBRIDGE_HEADER_SIZE);
		return send_reply(state->client_fd, command, request, status, NULL, 0);
	}
	if (command == UHIDBRIDGE_CMD_DESTROY && length == 0) {
		destroy_device(state);
		return send_reply(state->client_fd, command, request, 0, NULL, 0);
	}
	return send_reply(state->client_fd, command, request, -EINVAL, NULL, 0);
}

static int make_listener(const char *path)
{
	struct sockaddr_un address = {0};
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || strlen(path) >= sizeof(address.sun_path))
		return -1;
	unlink(path);
	address.sun_family = AF_UNIX;
	strncpy(address.sun_path, path, sizeof(address.sun_path) - 1);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    listen(fd, 1) < 0) {
		close(fd);
		return -1;
	}
	if (chmod(path, 0660) < 0)
		fprintf(stderr, "uhidbridge: chmod %s: %s\n", path, strerror(errno));
	if (chown(path, 0, PROXY_UID_DEFAULT) < 0)
		fprintf(stderr, "uhidbridge: chown %s: %s\n", path, strerror(errno));
	return fd;
}

static int adopt_init_listener(const char *path)
{
	const char *value = getenv(INIT_SOCKET_ENV);
	struct sockaddr_un address = {0};
	struct stat fd_status;
	struct stat path_status;
	socklen_t address_size = sizeof(address);
	char *end = NULL;
	long parsed;
	int fd, type = 0;
	socklen_t type_size = sizeof(type);

	if (!value)
		return -ENOENT;
	errno = 0;
	parsed = strtol(value, &end, 10);
	if (unsetenv(INIT_SOCKET_ENV) < 0)
		return -errno;
	if (errno || !*value || !end || *end || parsed <= STDERR_FILENO ||
	    parsed > INT32_MAX)
		return -EINVAL;
	fd = (int)parsed;
	if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
	    fstat(fd, &fd_status) < 0 || !S_ISSOCK(fd_status.st_mode) ||
	    lstat(path, &path_status) < 0 || !S_ISSOCK(path_status.st_mode) ||
	    path_status.st_uid != 0 || path_status.st_gid != PROXY_UID_DEFAULT ||
	    (path_status.st_mode & 0777) != 0660 ||
	    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_size) < 0 ||
	    type != SOCK_STREAM ||
	    getsockname(fd, (struct sockaddr *)&address, &address_size) < 0 ||
	    address.sun_family != AF_UNIX || strcmp(address.sun_path, path) != 0 ||
	    listen(fd, 1) < 0) {
		int saved = errno ? errno : EINVAL;
		close(fd);
		return -saved;
	}
	return fd;
}

static int read_full(int fd, uint8_t *buffer, size_t length)
{
	size_t offset = 0;
	while (offset < length) {
		ssize_t n = recv(fd, buffer + offset, length - offset, 0);
		if (n == 0)
			return offset == 0 ? 0 : -1;
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		offset += (size_t)n;
	}
	return 1;
}

static int serve_client(struct bridge_state *state)
{
	uint8_t frame[UHIDBRIDGE_HEADER_SIZE + UHIDBRIDGE_MAX_PAYLOAD];
	struct pollfd fds[2];
	for (;;) {
		fds[0] = (struct pollfd){.fd = state->client_fd, .events = POLLIN};
		fds[1] = (struct pollfd){.fd = state->uhid_fd, .events = POLLIN};
		if (poll(fds, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (fds[1].revents & POLLIN) {
			struct uhid_event event;
			ssize_t n = read(state->uhid_fd, &event, sizeof(event));
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return -1;
			if (event.type == UHID_OPEN || event.type == UHID_START)
				fprintf(stderr, "uhidbridge: kernel event %u\n", event.type);
		}
		if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL))
			return 0;
		if (fds[0].revents & POLLIN) {
			int read_result = read_full(state->client_fd, frame,
				UHIDBRIDGE_HEADER_SIZE);
			uint32_t payload_length;
			if (read_result == 0)
				return 0;
			if (read_result < 0)
				return -1;
			payload_length = uhidbridge_load_be32(frame + 12);
			if (payload_length > UHIDBRIDGE_MAX_PAYLOAD)
				return -1;
			read_result = read_full(state->client_fd,
				frame + UHIDBRIDGE_HEADER_SIZE, payload_length);
			if (read_result <= 0)
				return -1;
			if (process_frame(state, frame,
				UHIDBRIDGE_HEADER_SIZE + payload_length) < 0)
				return -1;
		}
	}
}

int main(int argc, char **argv)
{
	const char *socket_path = SOCKET_PATH_DEFAULT;
	uid_t peer_uid = PROXY_UID_DEFAULT;
	int listener, uhid_fd, inherited_listener = 0;
	int require_init_socket = 0;
	struct bridge_state state = {0};
	for (int i = 1; i < argc; ++i) {
		if (i + 1 < argc && strcmp(argv[i], "--socket") == 0) {
			socket_path = argv[++i];
		} else if (i + 1 < argc && strcmp(argv[i], "--peer-uid") == 0) {
			char *end = NULL;
			unsigned long value = strtoul(argv[++i], &end, 10);
			if (!*argv[i] || !end || *end || value > 0xffffffffUL) {
				fprintf(stderr, "invalid --peer-uid\n");
				return 2;
			}
			peer_uid = (uid_t)value;
		} else if (strcmp(argv[i], "--require-init-socket") == 0) {
			require_init_socket = 1;
		} else {
			fprintf(stderr, "usage: %s [--socket PATH] [--peer-uid UID] "
				"[--require-init-socket]\n", argv[0]);
			return 2;
		}
	}
	uhid_fd = open("/dev/uhid", O_RDWR | O_CLOEXEC);
	if (uhid_fd < 0) {
		perror("open /dev/uhid");
		return 1;
	}
	listener = strcmp(socket_path, SOCKET_PATH_DEFAULT) == 0 ?
		adopt_init_listener(socket_path) : -ENOENT;
	if (listener >= 0) {
		inherited_listener = 1;
	} else if (listener == -ENOENT && !require_init_socket) {
		listener = make_listener(socket_path);
	} else {
		errno = -listener;
		listener = -1;
	}
	if (listener < 0) {
		perror("uhidbridge socket");
		close(uhid_fd);
		return 1;
	}
	fprintf(stderr, "uhidbridge: listening on %s\n", socket_path);
	for (;;) {
		int client = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
		struct ucred credentials = {0};
		socklen_t credentials_size = sizeof(credentials);
		if (client < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &credentials,
			       &credentials_size) < 0 || credentials.uid != peer_uid) {
			fprintf(stderr, "uhidbridge: rejected peer uid=%u (expected %u)\n",
				credentials.uid, peer_uid);
			close(client);
			continue;
		}
		memset(&state, 0, sizeof(state));
		state.uhid_fd = uhid_fd;
		state.client_fd = client;
		(void)serve_client(&state);
		destroy_device(&state);
		close(client);
	}
	if (!inherited_listener)
		unlink(socket_path);
	close(listener);
	close(uhid_fd);
	return 1;
}
