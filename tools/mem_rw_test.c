// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MEM_RW_DEV_PATH         "/dev/mem_rw"
#define MEM_RW_MAGIC            'M'
#define MEM_RW_BATCH_MAX        128
#define MEM_RW_BATCH_DATA_SIZE  256

struct batch_read_req {
	int32_t pid;
	uint32_t count;
	uint64_t addrs[MEM_RW_BATCH_MAX];
	uint32_t sizes[MEM_RW_BATCH_MAX];
	uint8_t data[MEM_RW_BATCH_MAX * MEM_RW_BATCH_DATA_SIZE];
	int32_t status[MEM_RW_BATCH_MAX];
};

/* The request is larger than the ioctl size field, so the command uses _IO. */
#define IOCTL_BATCH_READ _IO(MEM_RW_MAGIC, 3)

_Static_assert(sizeof(struct batch_read_req) == 34824,
	       "batch_read_req ABI size mismatch");

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s --batch <pid> [file]\n"
		"Input lines: <hex_addr> <size>\n"
		"If file is omitted, requests are read from stdin.\n",
		prog);
}

static int parse_pid(const char *text, int32_t *pid)
{
	char *end;
	long value;

	errno = 0;
	value = strtol(text, &end, 10);
	if (errno || *text == '\0' || *end != '\0' || value <= 0 ||
	    value > INT32_MAX)
		return -1;

	*pid = (int32_t)value;
	return 0;
}

static int parse_request_line(const char *line, uint64_t *addr, uint32_t *size)
{
	const char *p = line;
	char *end;
	unsigned long long parsed_addr;
	unsigned long parsed_size;

	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '\0' || *p == '\n' || *p == '#')
		return 0;

	errno = 0;
	parsed_addr = strtoull(p, &end, 16);
	if (errno || end == p)
		return -1;
	p = end;

	errno = 0;
	parsed_size = strtoul(p, &end, 0);
	if (errno || end == p || parsed_size > MEM_RW_BATCH_DATA_SIZE)
		return -1;

	while (*end == ' ' || *end == '\t' || *end == '\r')
		end++;
	if (*end != '\0' && *end != '\n' && *end != '#')
		return -1;

	*addr = (uint64_t)parsed_addr;
	*size = (uint32_t)parsed_size;
	return 1;
}

static int load_requests(FILE *input, struct batch_read_req *req)
{
	char line[512];
	unsigned int line_no = 0;

	while (fgets(line, sizeof(line), input)) {
		uint64_t addr;
		uint32_t size;
		int parsed;

		line_no++;
		parsed = parse_request_line(line, &addr, &size);
		if (parsed < 0) {
			fprintf(stderr, "Invalid request at line %u: %s", line_no,
				line);
			return -1;
		}
		if (!parsed)
			continue;
		if (req->count == MEM_RW_BATCH_MAX) {
			fprintf(stderr, "Too many requests; maximum is %u\n",
				MEM_RW_BATCH_MAX);
			return -1;
		}

		req->addrs[req->count] = addr;
		req->sizes[req->count] = size;
		req->count++;
	}

	if (ferror(input)) {
		perror("read input");
		return -1;
	}
	if (!req->count) {
		fprintf(stderr, "No batch requests found\n");
		return -1;
	}

	return 0;
}

static int print_results(const struct batch_read_req *req)
{
	int failed = 0;
	uint32_t i;

	for (i = 0; i < req->count; i++) {
		int32_t status = req->status[i];
		uint32_t j;

		printf("0x%" PRIx64 " ", req->addrs[i]);
		if (status < 0) {
			printf("ERROR(%" PRId32 ")\n", status);
			fprintf(stderr, "0x%" PRIx64 ": %s (%" PRId32 ")\n",
				req->addrs[i], strerror(-status), status);
			failed = 1;
			continue;
		}
		if ((uint32_t)status > req->sizes[i] ||
		    status > MEM_RW_BATCH_DATA_SIZE) {
			fprintf(stderr, "0x%" PRIx64 ": invalid kernel status %" PRId32
				"\n", req->addrs[i], status);
			return 1;
		}

		for (j = 0; j < (uint32_t)status; j++)
			printf("%02x", req->data[i * MEM_RW_BATCH_DATA_SIZE + j]);
		putchar('\n');

		if ((uint32_t)status != req->sizes[i]) {
			fprintf(stderr,
				"0x%" PRIx64 ": short read %" PRId32 "/%" PRIu32
				" bytes\n",
				req->addrs[i], status, req->sizes[i]);
			failed = 1;
		}
	}

	return failed;
}

int main(int argc, char **argv)
{
	struct batch_read_req *req;
	FILE *input = stdin;
	int fd;
	int ret;

	if ((argc != 3 && argc != 4) || strcmp(argv[1], "--batch")) {
		usage(argv[0]);
		return 2;
	}

	req = calloc(1, sizeof(*req));
	if (!req) {
		perror("calloc");
		return 1;
	}
	if (parse_pid(argv[2], &req->pid)) {
		fprintf(stderr, "Invalid pid: %s\n", argv[2]);
		free(req);
		return 2;
	}

	if (argc == 4) {
		input = fopen(argv[3], "r");
		if (!input) {
			perror(argv[3]);
			free(req);
			return 1;
		}
	}
	if (load_requests(input, req)) {
		if (input != stdin)
			fclose(input);
		free(req);
		return 2;
	}
	if (input != stdin)
		fclose(input);

	fd = open(MEM_RW_DEV_PATH, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		perror("open(" MEM_RW_DEV_PATH ")");
		free(req);
		return 1;
	}

	ret = ioctl(fd, IOCTL_BATCH_READ, req);
	if (ret < 0) {
		perror("ioctl(IOCTL_BATCH_READ)");
		close(fd);
		free(req);
		return 1;
	}

	ret = print_results(req);
	close(fd);
	free(req);
	return ret;
}
