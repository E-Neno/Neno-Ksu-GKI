// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#define MEM_RW_DEV_PATH         "/dev/mem_rw"
#define MEM_RW_MAGIC            'M'
#define MEM_RW_READ             _IOWR(MEM_RW_MAGIC, 1, struct mem_rw_req)
#define DAEMON_PORT             13338
#define CONNECTION_TIMEOUT_SEC  30
#define MAX_REQUEST_BYTES       (64 * 1024)
#define MAX_REQUESTS            128
#define MAX_READ_SIZE           256
#define LINE_BUFFER_SIZE        512
#define RECV_BUFFER_SIZE        4096

struct mem_rw_req {
	int32_t pid;
	uint64_t addr;
	uint64_t size;
	uint64_t buf;
};

struct read_item {
	uint64_t addr;
	uint32_t size;
};

struct line_reader {
	int fd;
	uint8_t buffer[RECV_BUFFER_SIZE];
	size_t pos;
	size_t len;
	size_t total;
};

static volatile sig_atomic_t stop_requested;
static int listen_fd = -1;

static void handle_termination_signal(int signo)
{
	int fd;

	(void)signo;
	stop_requested = 1;
	fd = listen_fd;
	listen_fd = -1;
	if (fd >= 0)
		close(fd);
}

static int install_signal_handlers(void)
{
	struct sigaction action;

	memset(&action, 0, sizeof(action));
	action.sa_handler = handle_termination_signal;
	sigemptyset(&action.sa_mask);
	if (sigaction(SIGTERM, &action, NULL) < 0 ||
	    sigaction(SIGINT, &action, NULL) < 0)
		return -1;

	memset(&action, 0, sizeof(action));
	action.sa_handler = SIG_IGN;
	sigemptyset(&action.sa_mask);
	return sigaction(SIGPIPE, &action, NULL);
}

static int send_all(int fd, const void *data, size_t size)
{
	const uint8_t *p = data;

	while (size) {
		ssize_t sent = send(fd, p, size, 0);

		if (sent < 0) {
			if (errno == EINTR && !stop_requested)
				continue;
			return -1;
		}
		if (!sent)
			return -1;
		p += sent;
		size -= (size_t)sent;
	}

	return 0;
}

static int read_line(struct line_reader *reader, char *line, size_t capacity)
{
	size_t used = 0;

	for (;;) {
		uint8_t ch;

		if (reader->pos == reader->len) {
			ssize_t received;

			received = recv(reader->fd, reader->buffer,
					RECV_BUFFER_SIZE, 0);
			if (received < 0) {
				if (errno == EINTR && !stop_requested)
					continue;
				return -errno;
			}
			if (!received) {
				if (!used)
					return 0;
				line[used] = '\0';
				return 1;
			}
			reader->pos = 0;
			reader->len = (size_t)received;
		}

		ch = reader->buffer[reader->pos++];
		if (++reader->total > MAX_REQUEST_BYTES)
			return -E2BIG;
		if (ch == '\n') {
			if (used && line[used - 1] == '\r')
				used--;
			line[used] = '\0';
			return 1;
		}
		if (used + 1 >= capacity)
			return -EMSGSIZE;
		line[used++] = (char)ch;
	}
}

static int parse_pid(const char *line, int32_t *pid)
{
	char *end;
	long value;

	errno = 0;
	value = strtol(line, &end, 10);
	while (*end == ' ' || *end == '\t')
		end++;
	if (errno || end == line || *end != '\0' || value <= 0 ||
	    value > INT32_MAX)
		return -1;

	*pid = (int32_t)value;
	return 0;
}

static int parse_read_item(const char *line, struct read_item *item)
{
	char *end;
	const char *p = line;
	unsigned long long addr;
	unsigned long size;

	while (*p == ' ' || *p == '\t')
		p++;
	errno = 0;
	addr = strtoull(p, &end, 16);
	if (errno || end == p)
		return -1;
	p = end;

	errno = 0;
	size = strtoul(p, &end, 0);
	if (errno || end == p || !size || size > MAX_READ_SIZE)
		return -1;
	while (*end == ' ' || *end == '\t')
		end++;
	if (*end != '\0')
		return -1;

	item->addr = (uint64_t)addr;
	item->size = (uint32_t)size;
	return 0;
}

static int send_item_result(int client_fd, int mem_fd, int32_t pid,
			    const struct read_item *item)
{
	struct mem_rw_req req;
	uint8_t data[MAX_READ_SIZE];
	char response[64 + MAX_READ_SIZE * 2];
	size_t used;
	uint32_t i;
	int nr;

	req.pid = pid;
	req.addr = item->addr;
	req.size = item->size;
	req.buf = (uint64_t)(uintptr_t)data;

	nr = ioctl(mem_fd, MEM_RW_READ, &req);
	if (nr != (int)item->size) {
		int length = snprintf(response, sizeof(response),
				      "0x%" PRIx64 " ERROR\n", item->addr);

		if (length < 0 || (size_t)length >= sizeof(response))
			return -1;
		return send_all(client_fd, response, (size_t)length);
	}

	used = (size_t)snprintf(response, sizeof(response),
				"0x%" PRIx64 " ", item->addr);
	for (i = 0; i < item->size; i++) {
		int length = snprintf(response + used, sizeof(response) - used,
				      "%02x", data[i]);

		if (length != 2)
			return -1;
		used += 2;
	}
	response[used++] = '\n';
	return send_all(client_fd, response, used);
}

static int handle_client(int client_fd, int mem_fd)
{
	struct line_reader reader = { .fd = client_fd };
	struct read_item items[MAX_REQUESTS];
	char line[LINE_BUFFER_SIZE];
	int32_t pid;
	size_t count = 0;
	size_t i;
	int ret;

	ret = read_line(&reader, line, sizeof(line));
	if (ret <= 0 || parse_pid(line, &pid))
		goto protocol_error;

	for (;;) {
		ret = read_line(&reader, line, sizeof(line));
		if (ret <= 0)
			goto protocol_error;
		if (!line[0])
			break;
		if (count == MAX_REQUESTS || parse_read_item(line, &items[count]))
			goto protocol_error;
		count++;
	}

	for (i = 0; i < count; i++) {
		if (send_item_result(client_fd, mem_fd, pid, &items[i]))
			return -1;
	}
	return send_all(client_fd, "\n", 1);

protocol_error:
	(void)send_all(client_fd, "ERROR\n\n", 7);
	return -1;
}

static int configure_client_socket(int fd)
{
	const int enabled = 1;
	struct timeval timeout = {
		.tv_sec = CONNECTION_TIMEOUT_SEC,
		.tv_usec = 0,
	};

	if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enabled,
		       sizeof(enabled)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
		       sizeof(timeout)) < 0 ||
	    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
		       sizeof(timeout)) < 0)
		return -1;
	return 0;
}

int main(void)
{
	const int enabled = 1;
	struct sockaddr_in address;
	int mem_fd;
	int fd;

	if (install_signal_handlers()) {
		perror("sigaction");
		return 1;
	}

	mem_fd = open(MEM_RW_DEV_PATH, O_RDWR | O_CLOEXEC);
	if (mem_fd < 0) {
		perror("open(" MEM_RW_DEV_PATH ")");
		return 1;
	}

	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		perror("socket");
		close(mem_fd);
		return 1;
	}
	if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled,
		       sizeof(enabled)) < 0) {
		perror("setsockopt(SO_REUSEADDR)");
		close(fd);
		close(mem_fd);
		return 1;
	}

	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	address.sin_port = htons(DAEMON_PORT);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
	    listen(fd, 4) < 0) {
		perror("bind/listen");
		close(fd);
		close(mem_fd);
		return 1;
	}

	listen_fd = fd;
	fprintf(stderr, "mem_rw_daemon: listening on 0.0.0.0:%d\n",
		DAEMON_PORT);
	while (!stop_requested) {
		int client_fd = accept4(fd, NULL, NULL, SOCK_CLOEXEC);

		if (client_fd < 0) {
			if (errno == EINTR)
				continue;
			if (stop_requested || errno == EBADF)
				break;
			perror("accept4");
			continue;
		}
		if (configure_client_socket(client_fd))
			perror("configure client socket");
		else
			(void)handle_client(client_fd, mem_fd);
		close(client_fd);
	}

	if (listen_fd >= 0) {
		close(listen_fd);
		listen_fd = -1;
	}
	close(mem_fd);
	fprintf(stderr, "mem_rw_daemon: stopped\n");
	return 0;
}
