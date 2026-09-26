/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/* Focused live test for reserve failure and session cleanup. */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "kernel/hwbp_uapi.h"

static int read_full(int fd, void *buffer, size_t size)
{
	unsigned char *cursor = buffer;

	while (size) {
		ssize_t count = read(fd, cursor, size);

		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0)
			return -1;
		cursor += count;
		size -= (size_t)count;
	}
	return 0;
}

static int write_full(int fd, const void *buffer, size_t size)
{
	const unsigned char *cursor = buffer;

	while (size) {
		ssize_t count = write(fd, cursor, size);

		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0)
			return -1;
		cursor += count;
		size -= (size_t)count;
	}
	return 0;
}

int main(int argc, char **argv)
{
	uint64_t addresses[HWBP_V2_MAX_BREAKPOINTS] = { 0 };
	uint32_t ids[HWBP_V2_MAX_BREAKPOINTS] = { 0 };
	struct hwbp_v2_session session = { 0 };
	int address_pipe[2] = { -1, -1 };
	int release_pipe[2] = { -1, -1 };
	pid_t child = -1;
	int fd = -1;
	int status = 0;
	int successes = 0;
	int reserve_errno = 0;
	int ret = 1;
	unsigned int index;
	char stop = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: %s /dev/zx????\n", argv[0]);
		return 2;
	}
	if (pipe(address_pipe) || pipe(release_pipe)) {
		perror("pipe");
		return 2;
	}
	child = fork();
	if (child < 0) {
		perror("fork");
		return 2;
	}
	if (!child) {
		volatile uint64_t watched[HWBP_V2_MAX_BREAKPOINTS]
			__attribute__((aligned(8))) = { 0 };

		close(address_pipe[0]);
		close(release_pipe[1]);
		for (index = 0; index < HWBP_V2_MAX_BREAKPOINTS; index++)
			addresses[index] = (uint64_t)(uintptr_t)&watched[index];
		if (write_full(address_pipe[1], addresses, sizeof(addresses)))
			_exit(2);
		if (read_full(release_pipe[0], &stop, sizeof(stop)))
			_exit(3);
		_exit(0);
	}

	close(address_pipe[1]);
	close(release_pipe[0]);
	if (read_full(address_pipe[0], addresses, sizeof(addresses)))
		goto cleanup;
	fd = open(argv[1], O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		perror("open hwbp");
		goto cleanup;
	}

	session.version = HWBP_V2_ABI_VERSION;
	session.lease_ms = HWBP_V2_SESSION_DEFAULT_LEASE_MS;
	if (ioctl(fd, HWBP_V2_SESSION_BEGIN, &session) < 0) {
		perror("SESSION_BEGIN");
		goto cleanup;
	}
	for (index = 0; index < HWBP_V2_MAX_BREAKPOINTS; index++) {
		struct hwbp_v2_bp_config config = {
			.version = HWBP_V2_ABI_VERSION,
			.session_id = session.session_id,
			.tid = child,
			.type = HWBP_TYPE_W,
			.addr = addresses[index],
			.len = 8,
		};

		if (ioctl(fd, HWBP_V2_BP_ADD, &config) < 0) {
			reserve_errno = errno;
			printf("reserve_failure index=%d errno=%d(%s) successes=%d\n",
			       index, reserve_errno, strerror(reserve_errno), successes);
			break;
		}
		ids[successes++] = config.breakpoint_id;
	}
	if (reserve_errno != ENOSPC) {
		fprintf(stderr, "expected ENOSPC after at least one reserve\n");
		goto cleanup;
	}
	{
		struct hwbp_v2_bp_control clear = {
			.version = HWBP_V2_ABI_VERSION,
			.session_id = session.session_id,
		};

		if (ioctl(fd, HWBP_V2_BP_CLEAR, &clear) < 0) {
			perror("BP_CLEAR(all)");
			goto cleanup;
		}
	}
	{
		struct hwbp_v2_session revoke = {
			.version = HWBP_V2_ABI_VERSION,
			.session_id = session.session_id,
		};

		if (ioctl(fd, HWBP_V2_SESSION_REVOKE, &revoke) < 0) {
		perror("SESSION_REVOKE");
		goto cleanup;
		}
	}
	session.session_id = 0;
	ret = 0;
	printf("reserve-failure: PASS successes=%d\n", successes);

cleanup:
	if (fd >= 0 && session.session_id) {
		struct hwbp_v2_session revoke = {
			.version = HWBP_V2_ABI_VERSION,
			.session_id = session.session_id,
		};

		(void)ioctl(fd, HWBP_V2_SESSION_REVOKE, &revoke);
	}
	if (fd >= 0)
		close(fd);
	if (release_pipe[1] >= 0)
		(void)write_full(release_pipe[1], &stop, sizeof(stop));
	if (address_pipe[0] >= 0)
		close(address_pipe[0]);
	if (address_pipe[1] >= 0)
		close(address_pipe[1]);
	if (release_pipe[0] >= 0)
		close(release_pipe[0]);
	if (release_pipe[1] >= 0)
		close(release_pipe[1]);
	if (child > 0)
		(void)waitpid(child, &status, 0);
	return ret;
}
