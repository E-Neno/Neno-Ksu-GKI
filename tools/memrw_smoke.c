#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

struct mem_rw_req {
	int32_t pid;
	uint64_t addr;
	uint64_t size;
	uint64_t buf;
};

#define MEM_RW_MAGIC 'M'
#define MEM_RW_READ  _IOWR(MEM_RW_MAGIC, 1, struct mem_rw_req)
#define MEM_RW_WRITE _IOWR(MEM_RW_MAGIC, 2, struct mem_rw_req)

static void die_errno(const char *what)
{
	fprintf(stderr, "%s failed: %s\n", what, strerror(errno));
	exit(1);
}

static void must_write_all(int fd, const void *buf, size_t size, const char *what)
{
	const char *p = buf;

	while (size) {
		ssize_t n = write(fd, p, size);
		if (n < 0) {
			die_errno(what);
		}
		if (n == 0) {
			fprintf(stderr, "%s failed: short write\n", what);
			exit(1);
		}
		p += n;
		size -= (size_t)n;
	}
}

static void must_read_all(int fd, void *buf, size_t size, const char *what)
{
	char *p = buf;

	while (size) {
		ssize_t n = read(fd, p, size);
		if (n < 0) {
			die_errno(what);
		}
		if (n == 0) {
			fprintf(stderr, "%s failed: unexpected EOF\n", what);
			exit(1);
		}
		p += n;
		size -= (size_t)n;
	}
}

int main(void)
{
	static const char initial_msg[] = "memrw-child-initial";
	static const char written_msg[] = "memrw-write-ok";
	int info_pipe[2];
	int kick_pipe[2];
	pid_t child;

	if (pipe(info_pipe) < 0) {
		die_errno("pipe(info)");
	}
	if (pipe(kick_pipe) < 0) {
		die_errno("pipe(kick)");
	}

	child = fork();
	if (child < 0) {
		die_errno("fork");
	}

	if (child == 0) {
		char *target_buf;
		uint64_t addr;
		char kick;

		close(info_pipe[0]);
		close(kick_pipe[1]);

		target_buf = malloc(128);
		if (!target_buf) {
			die_errno("malloc");
		}

		memset(target_buf, 0, 128);
		memcpy(target_buf, initial_msg, sizeof(initial_msg));
		addr = (uint64_t)(uintptr_t)target_buf;
		must_write_all(info_pipe[1], &addr, sizeof(addr), "child->parent addr");

		must_read_all(kick_pipe[0], &kick, 1, "parent->child kick");

		if (strcmp(target_buf, written_msg) != 0) {
			fprintf(stderr, "child verify failed: got=\"%s\" expected=\"%s\"\n",
				target_buf, written_msg);
			_exit(2);
		}

		_exit(0);
	}

	close(info_pipe[1]);
	close(kick_pipe[0]);

	{
		uint64_t remote_addr = 0;
		int fd;
		char read_buf[128];
		struct mem_rw_req req;
		int rc;
		int status;

		must_read_all(info_pipe[0], &remote_addr, sizeof(remote_addr), "child addr");

		fd = open("/dev/mem_rw", O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			die_errno("open(/dev/mem_rw)");
		}

		memset(read_buf, 0, sizeof(read_buf));
		memset(&req, 0, sizeof(req));
		req.pid = child;
		req.addr = remote_addr;
		req.size = sizeof(initial_msg);
		req.buf = (uint64_t)(uintptr_t)read_buf;

		rc = ioctl(fd, MEM_RW_READ, &req);
		if (rc < 0) {
			die_errno("ioctl(MEM_RW_READ)");
		}
		if (rc != (int)sizeof(initial_msg)) {
			fprintf(stderr, "MEM_RW_READ returned %d, expected %zu\n",
				rc, sizeof(initial_msg));
			return 1;
		}
		if (memcmp(read_buf, initial_msg, sizeof(initial_msg)) != 0) {
			fprintf(stderr, "read verify failed: got=\"%s\" expected=\"%s\"\n",
				read_buf, initial_msg);
			return 1;
		}

		memset(&req, 0, sizeof(req));
		req.pid = child;
		req.addr = remote_addr;
		req.size = sizeof(written_msg);
		req.buf = (uint64_t)(uintptr_t)written_msg;

		rc = ioctl(fd, MEM_RW_WRITE, &req);
		if (rc < 0) {
			die_errno("ioctl(MEM_RW_WRITE)");
		}
		if (rc != (int)sizeof(written_msg)) {
			fprintf(stderr, "MEM_RW_WRITE returned %d, expected %zu\n",
				rc, sizeof(written_msg));
			return 1;
		}

		memset(read_buf, 0, sizeof(read_buf));
		memset(&req, 0, sizeof(req));
		req.pid = child;
		req.addr = remote_addr;
		req.size = sizeof(written_msg);
		req.buf = (uint64_t)(uintptr_t)read_buf;

		rc = ioctl(fd, MEM_RW_READ, &req);
		if (rc < 0) {
			die_errno("ioctl(MEM_RW_READ second)");
		}
		if (rc != (int)sizeof(written_msg)) {
			fprintf(stderr, "second MEM_RW_READ returned %d, expected %zu\n",
				rc, sizeof(written_msg));
			return 1;
		}
		if (memcmp(read_buf, written_msg, sizeof(written_msg)) != 0) {
			fprintf(stderr, "write-back verify failed: got=\"%s\" expected=\"%s\"\n",
				read_buf, written_msg);
			return 1;
		}

		must_write_all(kick_pipe[1], "!", 1, "kick child");

		if (waitpid(child, &status, 0) < 0) {
			die_errno("waitpid");
		}
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			fprintf(stderr, "child exit status=%d\n", status);
			return 1;
		}

		printf("mem_rw smoke test passed: pid=%d addr=0x%" PRIx64 "\n",
		       child, remote_addr);
		close(fd);
	}

	return 0;
}
