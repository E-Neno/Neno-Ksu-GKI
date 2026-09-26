// SPDX-License-Identifier: GPL-2.0

#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "hwbp_uapi.h"

_Static_assert(sizeof(struct hwbp_registers) == 288,
	       "hwbp_registers ABI mismatch");
_Static_assert(sizeof(struct hwbp_hit) == 352, "hwbp_hit ABI mismatch");
_Static_assert(sizeof(struct hwbp_config) == 32, "hwbp_config ABI mismatch");
_Static_assert(sizeof(struct hwbp_get_hits) == 64,
	       "hwbp_get_hits ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_query) == 80,
	       "hwbp_v2_query ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_session) == 48,
	       "hwbp_v2_session ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_target) == 64,
	       "hwbp_v2_target ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_bp_config) == 56,
	       "hwbp_v2_bp_config ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_bp_control) == 40,
	       "hwbp_v2_bp_control ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_get_hits) == 88,
	       "hwbp_v2_get_hits ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_capture_descriptor) == 32,
	       "hwbp_v2_capture_descriptor ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_capture_result) == 24,
	       "hwbp_v2_capture_result ABI mismatch");
_Static_assert(sizeof(struct hwbp_hit_capture) == 1072,
	       "hwbp_hit_capture ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_bp_capture_config) == 88,
	       "hwbp_v2_bp_capture_config ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_get_capture_hits) == 96,
	       "hwbp_v2_get_capture_hits ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_mem_item) == 16,
	       "hwbp_v2_mem_item ABI mismatch");
_Static_assert(sizeof(struct hwbp_v2_mem_batch) == 72,
	       "hwbp_v2_mem_batch ABI mismatch");

#define HWBP_DEVICE_NAME_LEN 6U
#define HWBP_DEVICE_NAME_PREFIX "zx"
#define HWBP_DEVICE_NAME_PREFIX_LEN 2U
#define HWBP_MISC_MAJOR 10U
#define HWBP_TEST_POINTER_TAG UINT64_C(0xb400000000000000)
#define HWBP_TEST_POINTER_MASK UINT64_C(0x00ffffffffffffff)

/* Kept local so the versioned breakpoint UAPI remains unchanged. */
#define HWBP_OP_RENAME_PROCESS 0x808U

static const char *const hwbp_reserved_device_names[] = {
	"ashmem",
	"binder",
	"cpuctl",
	"device",
	"mapper",
	"random",
	"rfkill",
	"socket",
	"system",
	"uinput",
	"vendor",
};

static volatile sig_atomic_t stop_requested;
static volatile uint64_t capture_execute_sink;

static uint64_t capture_tag_pointer(const void *pointer)
{
	return ((uint64_t)(uintptr_t)pointer & HWBP_TEST_POINTER_MASK) |
	       HWBP_TEST_POINTER_TAG;
}

__attribute__((noinline, aligned(4))) static void capture_execute_target(
	const uint8_t *first, const uint8_t *second, const uint8_t *third)
{
	capture_execute_sink ^= first[0] ^ second[0] ^ third[0];
	__asm__ __volatile__("" : : "r"(first), "r"(second), "r"(third) : "memory");
}

static int device_name_is_candidate(const char *name)
{
	size_t index;

	if (strlen(name) != HWBP_DEVICE_NAME_LEN)
		return 0;
	if (memcmp(name, HWBP_DEVICE_NAME_PREFIX,
		   HWBP_DEVICE_NAME_PREFIX_LEN))
		return 0;
	for (index = 0; index < HWBP_DEVICE_NAME_LEN; index++) {
		if (name[index] < 'a' || name[index] > 'z')
			return 0;
	}
	for (index = 0; index < sizeof(hwbp_reserved_device_names) /
				 sizeof(hwbp_reserved_device_names[0]); index++) {
		if (!strcmp(name, hwbp_reserved_device_names[index]))
			return 0;
	}
	return 1;
}

static int device_metadata_is_candidate(const struct stat *metadata)
{
	return S_ISCHR(metadata->st_mode) && metadata->st_uid == 0 &&
	       metadata->st_gid == 0 &&
	       major(metadata->st_rdev) == HWBP_MISC_MAJOR;
}

static int misc_registry_matches_candidate(const char *name, dev_t device)
{
	char registered_name[256];
	unsigned int registered_minor;
	FILE *registry;
	int registry_fd;
	int result = 0;
	int saved_errno;

	registry_fd = open("/proc/misc", O_RDONLY | O_CLOEXEC);
	if (registry_fd < 0)
		return -errno;
	registry = fdopen(registry_fd, "r");
	if (!registry) {
		saved_errno = errno;
		close(registry_fd);
		return -saved_errno;
	}

	while (fscanf(registry, "%u %255s", &registered_minor,
		      registered_name) == 2) {
		if (registered_minor == minor(device) &&
		    !strcmp(registered_name, name)) {
			result = 1;
			break;
		}
	}
	if (ferror(registry)) {
		saved_errno = errno ? errno : EIO;
		result = -saved_errno;
	}
	if (fclose(registry) && result >= 0)
		result = -errno;
	return result;
}

static int open_hwbp_device(void)
{
	DIR *directory;
	int found_fd = -1;
	int result_errno = ENOENT;

	directory = opendir("/dev");
	if (!directory)
		return -1;

	for (;;) {
		struct dirent *entry;
		struct stat metadata;
		int candidate_fd;
		int registry_match;

		errno = 0;
		entry = readdir(directory);
		if (!entry) {
			if (errno && found_fd < 0)
				result_errno = errno;
			break;
		}
		if (!device_name_is_candidate(entry->d_name))
			continue;
		candidate_fd = openat(dirfd(directory), entry->d_name,
				      O_RDONLY | O_CLOEXEC | O_NOFOLLOW |
				      O_NONBLOCK);
		if (candidate_fd < 0)
			continue;
		if (fstat(candidate_fd, &metadata) ||
		    !device_metadata_is_candidate(&metadata)) {
			close(candidate_fd);
			continue;
		}
		registry_match = misc_registry_matches_candidate(
			entry->d_name, metadata.st_rdev);
		if (registry_match < 0) {
			result_errno = -registry_match;
			close(candidate_fd);
			if (found_fd >= 0) {
				close(found_fd);
				found_fd = -1;
			}
			break;
		}
		if (!registry_match) {
			close(candidate_fd);
			continue;
		}
		if (found_fd >= 0) {
			close(candidate_fd);
			close(found_fd);
			found_fd = -1;
			result_errno = EEXIST;
			break;
		}
		found_fd = candidate_fd;
	}

	if (closedir(directory) && found_fd >= 0) {
		result_errno = errno;
		close(found_fd);
		found_fd = -1;
	}
	if (found_fd < 0)
		errno = result_errno;
	return found_fd;
}

static int rename_current_process(int fd, const char *name)
{
	if (!name)
		return 0;
	if (!name[0])
		return -EINVAL;
	if (ioctl(fd, HWBP_OP_RENAME_PROCESS, name) < 0)
		return -errno;
	return 0;
}

static int open_client_device(const char *process_name)
{
	int fd;
	int ret;

	fd = open_hwbp_device();
	if (fd < 0) {
		if (errno == EEXIST)
			fputs("hardware-breakpoint device discovery is ambiguous\n",
			      stderr);
		else
			perror("discover hardware-breakpoint device");
		return -1;
	}
	ret = rename_current_process(fd, process_name);
	if (ret) {
		fprintf(stderr, "process rename failed: %s (%d)\n",
			strerror(-ret), ret);
		close(fd);
		return -1;
	}
	return fd;
}

static void handle_signal(int signo)
{
	(void)signo;
	stop_requested = 1;
}

static int install_signal_handlers(void)
{
	struct sigaction action;

	memset(&action, 0, sizeof(action));
	action.sa_handler = handle_signal;
	sigemptyset(&action.sa_mask);
	return sigaction(SIGINT, &action, NULL) ||
	       sigaction(SIGTERM, &action, NULL);
}

static int parse_u64(const char *text, uint64_t *value)
{
	char *end;
	unsigned long long parsed;

	errno = 0;
	parsed = strtoull(text, &end, 0);
	if (errno || !*text || *end)
		return -1;
	*value = (uint64_t)parsed;
	return 0;
}

static int parse_positive_int(const char *text, int *value)
{
	char *end;
	long parsed;

	errno = 0;
	parsed = strtol(text, &end, 10);
	if (errno || !*text || *end || parsed <= 0 || parsed > INT32_MAX)
		return -1;
	*value = (int)parsed;
	return 0;
}

static int parse_type(const char *text, uint32_t *type)
{
	if (!strcmp(text, "r"))
		*type = HWBP_TYPE_R;
	else if (!strcmp(text, "w"))
		*type = HWBP_TYPE_W;
	else if (!strcmp(text, "rw"))
		*type = HWBP_TYPE_RW;
	else if (!strcmp(text, "x"))
		*type = HWBP_TYPE_X;
	else
		return -1;
	return 0;
}

static int add_breakpoint(int fd, int tid, uint64_t addr, uint32_t type,
			  uint32_t len, uint32_t *id)
{
	struct hwbp_config config = {
		.version = HWBP_ABI_VERSION,
		.tid = tid,
		.type = type,
		.addr = addr,
		.len = len,
	};

	if (ioctl(fd, HWBP_OP_ADD, &config) < 0)
		return -errno;
	if (!config.breakpoint_id)
		return -EPROTO;
	*id = config.breakpoint_id;
	return 0;
}

static int control_breakpoint(int fd, unsigned long operation, uint32_t id)
{
	struct hwbp_control control = {
		.version = HWBP_ABI_VERSION,
		.breakpoint_id = id,
	};

	if (ioctl(fd, operation, &control) < 0)
		return -errno;
	return 0;
}

static int clear_breakpoints(int fd)
{
	struct hwbp_control control = {
		.version = HWBP_ABI_VERSION,
	};

	if (ioctl(fd, HWBP_OP_CLEAR, &control) < 0)
		return -errno;
	return 0;
}

static int get_hits(int fd, uint32_t id, uint64_t after,
		    struct hwbp_hit *hits, uint32_t capacity,
		    struct hwbp_get_hits *result)
{
	struct hwbp_get_hits request = {
		.version = HWBP_ABI_VERSION,
		.breakpoint_id = id,
		.after_sequence = after,
		.out_ptr = (uint64_t)(uintptr_t)hits,
		.capacity = capacity,
	};

	if (ioctl(fd, HWBP_OP_GET_HITS, &request) < 0)
		return -errno;
	*result = request;
	return 0;
}

static int query_v2(int fd, struct hwbp_v2_query *result)
{
	struct hwbp_v2_query query = {
		.version = HWBP_V2_ABI_VERSION,
		.size = sizeof(query),
	};

	if (ioctl(fd, HWBP_V2_QUERY, &query) < 0)
		return -errno;
	if (query.version != HWBP_V2_ABI_VERSION ||
	    query.size != sizeof(query))
		return -EPROTO;
	*result = query;
	return 0;
}

static int begin_v2_session(int fd, struct hwbp_v2_session *session)
{
	memset(session, 0, sizeof(*session));
	session->version = HWBP_V2_ABI_VERSION;
	if (ioctl(fd, HWBP_V2_SESSION_BEGIN, session) < 0)
		return -errno;
	if (!session->session_id ||
	    session->lease_ms < HWBP_V2_SESSION_MIN_LEASE_MS ||
	    session->lease_ms > HWBP_V2_SESSION_MAX_LEASE_MS ||
	    !session->expires_at_boottime_ns)
		return -EPROTO;
	return 0;
}

static int revoke_v2_session(int fd, uint64_t session_id)
{
	struct hwbp_v2_session session = {
		.version = HWBP_V2_ABI_VERSION,
		.session_id = session_id,
	};

	if (ioctl(fd, HWBP_V2_SESSION_REVOKE, &session) < 0)
		return -errno;
	return 0;
}

static int open_v2_target(int fd, uint64_t session_id, pid_t pid,
			  struct hwbp_v2_target *result)
{
	struct hwbp_v2_target target = {
		.version = HWBP_V2_ABI_VERSION,
		.pid = pid,
		.session_id = session_id,
	};

	if (ioctl(fd, HWBP_V2_TARGET_OPEN, &target) < 0)
		return -errno;
	if (target.version != HWBP_V2_ABI_VERSION || target.pid != pid ||
	    target.session_id != session_id || !target.target_id ||
	    !target.starttime || target.flags || target.reserved0 ||
	    target.reserved[0] || target.reserved[1])
		return -EPROTO;
	*result = target;
	return 0;
}

static int validate_v2_target(int fd, const struct hwbp_v2_target *target)
{
	struct hwbp_v2_target request = {
		.version = HWBP_V2_ABI_VERSION,
		.pid = target->pid,
		.session_id = target->session_id,
		.target_id = target->target_id,
		.expected_starttime = target->starttime,
	};

	if (ioctl(fd, HWBP_V2_TARGET_VALIDATE, &request) < 0)
		return -errno;
	if (request.version != HWBP_V2_ABI_VERSION ||
	    request.pid != target->pid ||
	    request.session_id != target->session_id ||
	    request.target_id != target->target_id ||
	    request.expected_starttime != target->starttime ||
	    request.starttime != target->starttime || request.flags ||
	    request.reserved0 || request.reserved[0] || request.reserved[1])
		return -EPROTO;
	return 0;
}

static int close_v2_target(int fd, const struct hwbp_v2_target *target)
{
	struct hwbp_v2_target request = {
		.version = HWBP_V2_ABI_VERSION,
		.pid = target->pid,
		.session_id = target->session_id,
		.target_id = target->target_id,
		.expected_starttime = target->starttime,
	};

	if (ioctl(fd, HWBP_V2_TARGET_CLOSE, &request) < 0)
		return -errno;
	return 0;
}

static int read_v2_target(int fd, const struct hwbp_v2_target *target,
			  uint64_t addr, void *data, uint32_t size)
{
	struct hwbp_v2_mem_item item = {
		.addr = addr,
		.size = size,
	};
	int32_t status = 0;
	struct hwbp_v2_mem_batch request = {
		.version = HWBP_V2_ABI_VERSION,
		.pid = target->pid,
		.session_id = target->session_id,
		.target_id = target->target_id,
		.items_ptr = (uint64_t)(uintptr_t)&item,
		.data_ptr = (uint64_t)(uintptr_t)data,
		.status_ptr = (uint64_t)(uintptr_t)&status,
		.count = 1,
		.data_capacity = size,
	};

	if (ioctl(fd, HWBP_V2_MEM_BATCH_READ, &request) < 0)
		return -errno;
	if (request.completed != 1 || request.target_id != target->target_id ||
	    request.flags || request.reserved || status != (int32_t)size)
		return -EPROTO;
	return 0;
}

static int add_v2_breakpoint(int fd, uint64_t session_id, int tid,
			     uint64_t addr, uint32_t type, uint32_t len,
			     uint32_t *id)
{
	struct hwbp_v2_bp_config config = {
		.version = HWBP_V2_ABI_VERSION,
		.session_id = session_id,
		.tid = tid,
		.type = type,
		.addr = addr,
		.len = len,
	};

	if (ioctl(fd, HWBP_V2_BP_ADD, &config) < 0)
		return -errno;
	if (!config.breakpoint_id)
		return -EPROTO;
	*id = config.breakpoint_id;
	return 0;
}

static int add_v2_capture_breakpoint(
	int fd, uint64_t session_id, uint64_t target_id, int tid,
	uint64_t addr, uint32_t type, uint32_t len,
	const struct hwbp_v2_capture_descriptor *descriptors,
	uint32_t descriptor_count, uint32_t capture_data_size, uint32_t *id)
{
	struct hwbp_v2_bp_capture_config config = {
		.version = HWBP_V2_ABI_VERSION,
		.size = sizeof(config),
		.capture_version = HWBP_V2_CAPTURE_VERSION,
		.session_id = session_id,
		.target_id = target_id,
		.tid = tid,
		.type = type,
		.addr = addr,
		.len = len,
		.descriptors_ptr = (uint64_t)(uintptr_t)descriptors,
		.descriptor_count = descriptor_count,
		.capture_data_size = capture_data_size,
	};

	if (ioctl(fd, HWBP_V2_BP_ADD_CAPTURE, &config) < 0)
		return -errno;
	if (config.version != HWBP_V2_ABI_VERSION ||
	    config.size != sizeof(config) || !config.breakpoint_id ||
	    config.capture_version != HWBP_V2_CAPTURE_VERSION ||
	    config.session_id != session_id || config.target_id != target_id ||
	    config.tid != tid || config.type != type || config.addr != addr ||
	    config.len != len || config.flags ||
	    config.descriptors_ptr != (uint64_t)(uintptr_t)descriptors ||
	    config.descriptor_count != descriptor_count ||
	    config.capture_data_size != capture_data_size ||
	    config.reserved[0] || config.reserved[1])
		return -EPROTO;
	*id = config.breakpoint_id;
	return 0;
}

static int control_v2_breakpoint(int fd, unsigned long operation,
				 uint64_t session_id, uint32_t id)
{
	struct hwbp_v2_bp_control control = {
		.version = HWBP_V2_ABI_VERSION,
		.breakpoint_id = id,
		.session_id = session_id,
	};

	if (ioctl(fd, operation, &control) < 0)
		return -errno;
	return 0;
}

static int get_v2_hits(int fd, uint64_t session_id, uint32_t id,
		       uint64_t after, struct hwbp_hit *hits,
		       uint32_t capacity, struct hwbp_v2_get_hits *result)
{
	struct hwbp_v2_get_hits request = {
		.version = HWBP_V2_ABI_VERSION,
		.breakpoint_id = id,
		.session_id = session_id,
		.after_sequence = after,
		.out_ptr = (uint64_t)(uintptr_t)hits,
		.capacity = capacity,
	};

	if (ioctl(fd, HWBP_V2_BP_GET_HITS, &request) < 0)
		return -errno;
	*result = request;
	return 0;
}

static int get_v2_capture_hits(
	int fd, uint64_t session_id, uint32_t id, uint64_t after,
	struct hwbp_hit_capture *hits, uint32_t capacity,
	struct hwbp_v2_get_capture_hits *result)
{
	struct hwbp_v2_get_capture_hits request = {
		.version = HWBP_V2_ABI_VERSION,
		.breakpoint_id = id,
		.session_id = session_id,
		.after_sequence = after,
		.out_ptr = (uint64_t)(uintptr_t)hits,
		.capacity = capacity,
		.record_version = HWBP_V2_CAPTURE_HIT_VERSION,
		.record_size = sizeof(*hits),
	};

	if (ioctl(fd, HWBP_V2_BP_GET_CAPTURE_HITS, &request) < 0)
		return -errno;
	if (request.version != HWBP_V2_ABI_VERSION ||
	    request.breakpoint_id != id || request.session_id != session_id ||
	    request.after_sequence != after ||
	    request.out_ptr != (uint64_t)(uintptr_t)hits ||
	    request.capacity != capacity || request.count > capacity ||
	    request.record_version != HWBP_V2_CAPTURE_HIT_VERSION ||
	    request.record_size != sizeof(*hits) || request.flags ||
	    request.reserved0 || request.reserved[0] || request.reserved[1])
		return -EPROTO;
	*result = request;
	return 0;
}

static void print_hit(const struct hwbp_hit *hit)
{
	unsigned int index;

	printf("hit seq=%" PRIu64 " id=%" PRIu32 " tgid=%" PRId32
	       " tid=%" PRId32 " cpu=%" PRIu32 " time=%" PRIu64 "\n",
	       (uint64_t)hit->sequence, (uint32_t)hit->breakpoint_id,
	       (int32_t)hit->tgid, (int32_t)hit->tid, (uint32_t)hit->cpu,
	       (uint64_t)hit->timestamp_ns);
	printf("  configured=0x%016" PRIx64 " trigger=0x%016" PRIx64
	       " type=%" PRIu32 " len=%" PRIu32 "\n",
	       (uint64_t)hit->configured_addr, (uint64_t)hit->trigger_addr,
	       (uint32_t)hit->type, (uint32_t)hit->len);
	for (index = 0; index < 31; index++)
		printf("  x%-2u=0x%016" PRIx64 "%c", index,
		       (uint64_t)hit->registers.regs[index],
		       index % 2 ? '\n' : ' ');
	if (index % 2)
		putchar('\n');
	printf("  sp=0x%016" PRIx64 " pc=0x%016" PRIx64
	       " pstate=0x%016" PRIx64 "\n",
	       (uint64_t)hit->registers.sp, (uint64_t)hit->registers.pc,
	       (uint64_t)hit->registers.pstate);
	printf("  orig_x0=0x%016" PRIx64 " syscallno=%" PRId32 "\n",
	       (uint64_t)hit->registers.orig_x0,
	       (int32_t)hit->registers.syscallno);
}

static int capture_command(int tid, uint64_t addr, uint32_t type,
			   uint32_t len, int wanted_hits,
			   const char *process_name)
{
	struct hwbp_hit hits[HWBP_MAX_HITS_PER_READ];
	uint64_t sequence = 0;
	uint32_t id = 0;
	int fd;
	int seen = 0;
	int ret;

	fd = open_client_device(process_name);
	if (fd < 0)
		return 1;
	ret = add_breakpoint(fd, tid, addr, type, len, &id);
	if (!ret)
		ret = control_breakpoint(fd, HWBP_OP_ENABLE, id);
	if (ret) {
		fprintf(stderr, "breakpoint setup failed: %s (%d)\n",
			strerror(-ret), ret);
		close(fd);
		return 1;
	}
	printf("breakpoint id=%" PRIu32 " enabled; waiting for hits\n", id);

	while (!stop_requested && seen < wanted_hits) {
		struct hwbp_get_hits result = { 0 };
		uint32_t index;

		ret = get_hits(fd, id, sequence, hits, HWBP_MAX_HITS_PER_READ,
			       &result);
		if (ret) {
			fprintf(stderr, "get hits failed: %s (%d)\n",
				strerror(-ret), ret);
			break;
		}
		for (index = 0; index < result.count; index++) {
			print_hit(&hits[index]);
			seen++;
		}
		if (result.count) {
			sequence = result.next_sequence;
			if (seen < wanted_hits) {
				ret = control_breakpoint(fd, HWBP_OP_ENABLE, id);
				if (ret) {
					fprintf(stderr, "re-enable failed: %s (%d)\n",
						strerror(-ret), ret);
					break;
				}
			}
		} else {
			usleep(10000);
		}
	}

	(void)clear_breakpoints(fd);
	close(fd);
	return ret ? 1 : 0;
}

static int write_exact(int fd, const void *buffer, size_t size)
{
	const uint8_t *cursor = buffer;

	while (size) {
		ssize_t written = write(fd, cursor, size);

		if (written < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		cursor += written;
		size -= (size_t)written;
	}
	return 0;
}

static int read_exact(int fd, void *buffer, size_t size)
{
	uint8_t *cursor = buffer;

	while (size) {
		ssize_t received = read(fd, cursor, size);

		if (received < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (!received)
			return -1;
		cursor += received;
		size -= (size_t)received;
	}
	return 0;
}

static int selftest_command(const char *process_name)
{
	struct hwbp_hit hits[8];
	struct hwbp_get_hits result = { 0 };
	int address_pipe[2];
	int trigger_pipe[2];
	uint64_t addr;
	uint32_t id = 0;
	pid_t child;
	int status = 0;
	int fd = -1;
	int ret = -EIO;
	int attempt;
	char byte = 'x';

	if (pipe(address_pipe) || pipe(trigger_pipe)) {
		perror("pipe");
		return 1;
	}
	child = fork();
	if (child < 0) {
		perror("fork");
		return 1;
	}
	if (!child) {
		volatile uint64_t watched __attribute__((aligned(8))) = 0x11223344;
		uint64_t child_addr = (uint64_t)(uintptr_t)&watched;

		close(address_pipe[0]);
		close(trigger_pipe[1]);
		if (write_exact(address_pipe[1], &child_addr, sizeof(child_addr)) ||
		    read_exact(trigger_pipe[0], &byte, sizeof(byte)))
			_exit(2);
		watched++;
		__asm__ __volatile__("" : : "r"(watched) : "memory");
		_exit(0);
	}

	close(address_pipe[1]);
	close(trigger_pipe[0]);
	if (read_exact(address_pipe[0], &addr, sizeof(addr))) {
		fprintf(stderr, "failed to receive child address\n");
		goto cleanup;
	}
	fd = open_client_device(process_name);
	if (fd < 0)
		goto cleanup;
	ret = add_breakpoint(fd, child, addr, HWBP_TYPE_W, 8, &id);
	if (!ret)
		ret = control_breakpoint(fd, HWBP_OP_ENABLE, id);
	if (ret) {
		fprintf(stderr, "selftest setup failed: %s (%d)\n",
			strerror(-ret), ret);
		goto cleanup;
	}
	if (write_exact(trigger_pipe[1], &byte, sizeof(byte))) {
		ret = -errno;
		goto cleanup;
	}

	for (attempt = 0; attempt < 100; attempt++) {
		ret = get_hits(fd, id, 0, hits, 8, &result);
		if (ret || result.count)
			break;
		usleep(10000);
	}
	if (ret || !result.count) {
		fprintf(stderr, "selftest did not receive a hit%s\n",
			ret ? strerror(-ret) : "");
		ret = ret ? ret : -ETIMEDOUT;
		goto cleanup;
	}
	print_hit(&hits[0]);
	if (hits[0].tid != child || hits[0].configured_addr != addr ||
	    !hits[0].registers.pc || !hits[0].registers.sp) {
		fprintf(stderr, "selftest hit metadata is invalid\n");
		ret = -EPROTO;
		goto cleanup;
	}
	ret = 0;
	puts("selftest: PASS");

cleanup:
	if (fd >= 0) {
		(void)clear_breakpoints(fd);
		close(fd);
	}
	close(address_pipe[0]);
	close(trigger_pipe[1]);
	if (ret)
		(void)kill(child, SIGKILL);
	if (waitpid(child, &status, 0) < 0 && errno != ECHILD)
		perror("waitpid");
	return ret ? 1 : 0;
}

static int query_command(const char *process_name)
{
	struct hwbp_v2_query query;
	int fd;
	int ret;

	fd = open_client_device(process_name);
	if (fd < 0)
		return 1;
	ret = query_v2(fd, &query);
	if (ret) {
		fprintf(stderr, "v2 query failed: %s (%d)\n",
			strerror(-ret), ret);
		close(fd);
		return 1;
	}
	printf("hwbp v2 features=0x%016" PRIx64
	       " targets=%" PRIu32 " breakpoints=%" PRIu32 " hits=%" PRIu32
	       " batch=%" PRIu32 "x%" PRIu32 " data=%" PRIu32 "\n",
	       (uint64_t)query.features, (uint32_t)query.max_targets,
	       (uint32_t)query.max_breakpoints,
	       (uint32_t)query.max_hits_per_read,
	       (uint32_t)query.max_batch_items,
	       (uint32_t)query.max_item_size,
	       (uint32_t)query.max_batch_data);
	printf("lease=%" PRIu32 "/%" PRIu32 "/%" PRIu32
	       " ms hit-version=%" PRIu32 "\n",
	       (uint32_t)query.min_lease_ms,
	       (uint32_t)query.default_lease_ms,
	       (uint32_t)query.max_lease_ms,
	       (uint32_t)query.hit_record_version);
	close(fd);
	return 0;
}

static int selftest_v2_command(const char *process_name)
{
	const uint64_t required_features =
		HWBP_V2_FEATURE_SESSION | HWBP_V2_FEATURE_BP_CONTROL |
		HWBP_V2_FEATURE_HIT_CAPTURE |
		HWBP_V2_FEATURE_LEASE_CLEAR_ALL | HWBP_V2_FEATURE_HIT_POLL;
	struct hwbp_v2_session session = { 0 };
	struct hwbp_v2_get_hits result = { 0 };
	struct hwbp_v2_query query;
	struct hwbp_hit hits[8];
	int address_pipe[2];
	int trigger_pipe[2];
	uint64_t addr;
	uint32_t id = 0;
	pid_t child;
	int status = 0;
	int fd = -1;
	int ret = -EIO;
	char byte = 'x';

	if (pipe(address_pipe) || pipe(trigger_pipe)) {
		perror("pipe");
		return 1;
	}
	child = fork();
	if (child < 0) {
		perror("fork");
		return 1;
	}
	if (!child) {
		volatile uint64_t watched __attribute__((aligned(8))) = 0x55667788;
		uint64_t child_addr = (uint64_t)(uintptr_t)&watched;

		close(address_pipe[0]);
		close(trigger_pipe[1]);
		if (write_exact(address_pipe[1], &child_addr,
				sizeof(child_addr)) ||
		    read_exact(trigger_pipe[0], &byte, sizeof(byte)))
			_exit(2);
		watched++;
		__asm__ __volatile__("" : : "r"(watched) : "memory");
		_exit(0);
	}

	close(address_pipe[1]);
	close(trigger_pipe[0]);
	if (read_exact(address_pipe[0], &addr, sizeof(addr))) {
		fprintf(stderr, "failed to receive child address\n");
		goto cleanup;
	}
	fd = open_client_device(process_name);
	if (fd < 0)
		goto cleanup;
	ret = query_v2(fd, &query);
	if (ret || (query.features & required_features) != required_features) {
		fprintf(stderr, "required v2 breakpoint features unavailable\n");
		ret = ret ? ret : -EOPNOTSUPP;
		goto cleanup;
	}
	ret = begin_v2_session(fd, &session);
	if (!ret)
		ret = add_v2_breakpoint(fd, session.session_id, child, addr,
					HWBP_TYPE_W, 8, &id);
	if (!ret)
		ret = control_v2_breakpoint(fd, HWBP_V2_BP_ENABLE,
					    session.session_id, id);
	if (ret) {
		fprintf(stderr, "v2 selftest setup failed: %s (%d)\n",
			strerror(-ret), ret);
		goto cleanup;
	}
	if (write_exact(trigger_pipe[1], &byte, sizeof(byte))) {
		ret = -errno;
		goto cleanup;
	}

	{
		struct pollfd waiter = {
			.fd = fd,
			.events = POLLIN | POLLERR,
		};
		int poll_ret;

		do {
			poll_ret = poll(&waiter, 1, 1000);
		} while (poll_ret < 0 && errno == EINTR);
		if (poll_ret <= 0) {
			ret = poll_ret ? -errno : -ETIMEDOUT;
			goto cleanup;
		}
		ret = get_v2_hits(fd, session.session_id, id, 0, hits, 8,
				  &result);
	}
	if (ret || !result.count) {
		fprintf(stderr, "v2 selftest did not receive a hit%s\n",
			ret ? strerror(-ret) : "");
		ret = ret ? ret : -ETIMEDOUT;
		goto cleanup;
	}
	print_hit(&hits[0]);
	if (hits[0].version != HWBP_ABI_VERSION || hits[0].tid != child ||
	    hits[0].configured_addr != addr || !hits[0].registers.pc ||
	    !hits[0].registers.sp) {
		fprintf(stderr, "v2 selftest hit metadata is invalid\n");
		ret = -EPROTO;
		goto cleanup;
	}
	ret = 0;
	puts("selftest-v2: PASS");

cleanup:
	if (fd >= 0 && session.session_id) {
		int revoke_ret = revoke_v2_session(fd, session.session_id);

		if (!ret && revoke_ret)
			ret = revoke_ret;
	}
	if (fd >= 0)
		close(fd);
	close(address_pipe[0]);
	close(trigger_pipe[1]);
	if (ret)
		(void)kill(child, SIGKILL);
	if (waitpid(child, &status, 0) < 0 && errno != ECHILD)
		perror("waitpid");
	return ret ? 1 : 0;
}

struct capture_test_addresses {
	uint64_t execute_addr;
	uint64_t first_addr;
	uint64_t second_addr;
	uint64_t third_arg;
};

struct capture_test_expected {
	uint8_t first[16];
	uint8_t second[12];
	uint8_t third[8];
};

static int bytes_are_zero(const void *data, size_t size)
{
	const uint8_t *bytes = data;
	size_t index;

	for (index = 0; index < size; index++) {
		if (bytes[index])
			return 0;
	}
	return 1;
}

static int capture_hit_matches(
	const struct hwbp_hit_capture *capture, uint32_t breakpoint_id,
	pid_t child, const struct capture_test_addresses *addresses,
	const struct capture_test_expected *expected, uint64_t sequence)
{
	static const uint32_t sizes[] = { 16, 8, 4 };
	static const uint32_t offsets[] = { 0, 16, 24 };
	uint64_t resolved[] = {
		addresses->first_addr,
		addresses->second_addr + 4,
		addresses->third_arg - 4,
	};
	const uint8_t *expected_data[] = {
		expected->first,
		expected->second + 4,
		expected->third,
	};
	uint32_t index;

	if (capture->hit.version != HWBP_V2_CAPTURE_HIT_VERSION ||
	    capture->hit.breakpoint_id != breakpoint_id ||
	    capture->hit.sequence != sequence || capture->hit.tgid != child ||
	    capture->hit.tid != child ||
	    capture->hit.configured_addr != addresses->execute_addr ||
	    capture->hit.type != HWBP_TYPE_X || capture->hit.len != 4 ||
	    capture->hit.registers.regs[0] != addresses->first_addr ||
	    capture->hit.registers.regs[1] != addresses->second_addr ||
	    capture->hit.registers.regs[2] != addresses->third_arg ||
	    capture->hit.registers.pc != addresses->execute_addr ||
	    capture->capture_version != HWBP_V2_CAPTURE_VERSION ||
	    capture->capture_count != 3 || capture->capture_flags ||
	    capture->capture_data_size != 28 || capture->reserved)
		return 0;
	for (index = 0; index < 3; index++) {
		const struct hwbp_v2_capture_result *result =
			&capture->captures[index];

		if (result->address != resolved[index] ||
		    result->requested_size != sizes[index] ||
		    result->status != (int32_t)sizes[index] ||
		    result->data_offset != offsets[index] ||
		    result->data_size != sizes[index] ||
		    memcmp(capture->capture_data + offsets[index],
			   expected_data[index], sizes[index]))
			return 0;
	}
	if (!bytes_are_zero(&capture->captures[3],
			      sizeof(capture->captures) -
				      3 * sizeof(capture->captures[0])) ||
	    !bytes_are_zero(capture->capture_data + 28,
			      sizeof(capture->capture_data) - 28))
		return 0;
	return 1;
}

static int selftest_capture_v2_command(const char *process_name)
{
	const uint64_t required_features =
		HWBP_V2_FEATURE_SESSION | HWBP_V2_FEATURE_BP_CONTROL |
		HWBP_V2_FEATURE_HIT_CAPTURE | HWBP_V2_FEATURE_HIT_POLL |
		HWBP_V2_FEATURE_TARGET_IDENTITY |
		HWBP_V2_FEATURE_ATOMIC_HIT_MEMORY;
	struct hwbp_v2_capture_descriptor descriptors[3] = {
		{
			.mode = HWBP_V2_CAPTURE_REGISTER,
			.reg = 0,
			.size = 16,
		},
		{
			.mode = HWBP_V2_CAPTURE_REGISTER,
			.reg = 1,
			.offset = 4,
			.size = 8,
		},
		{
			.mode = HWBP_V2_CAPTURE_REGISTER,
			.reg = 2,
			.offset = -4,
			.size = 4,
		},
	};
	struct hwbp_v2_session session = { 0 };
	struct hwbp_v2_target target = { 0 };
	struct hwbp_v2_query query;
	struct capture_test_addresses addresses;
	int address_pipe[2] = { -1, -1 };
	int trigger_pipe[2] = { -1, -1 };
	int result_pipe[2] = { -1, -1 };
	uint64_t previous_sequence = 0;
	uint32_t breakpoint_id = 0;
	pid_t child = -1;
	int status = 0;
	int fd = -1;
	int ret = -EIO;
	uint32_t cycle;

	if (pipe(address_pipe) || pipe(trigger_pipe) || pipe(result_pipe)) {
		perror("pipe");
		goto cleanup;
	}
	child = fork();
	if (child < 0) {
		perror("fork");
		goto cleanup;
	}
	if (!child) {
		struct capture_test_expected expected;
		uint32_t requested_cycle;
		uint32_t index;

		close(address_pipe[0]);
		close(trigger_pipe[1]);
		close(result_pipe[0]);
		if (prctl(PR_SET_TAGGED_ADDR_CTRL, PR_TAGGED_ADDR_ENABLE,
			  0, 0, 0))
			_exit(5);
		memset(&addresses, 0, sizeof(addresses));
		addresses.execute_addr =
			(uint64_t)(uintptr_t)&capture_execute_target;
		addresses.first_addr = capture_tag_pointer(expected.first);
		addresses.second_addr = (uint64_t)(uintptr_t)expected.second;
		addresses.third_arg =
			(uint64_t)(uintptr_t)(expected.third + 4);
		if (write_exact(address_pipe[1], &addresses,
				sizeof(addresses)))
			_exit(2);
		for (;;) {
			if (read_exact(trigger_pipe[0], &requested_cycle,
				       sizeof(requested_cycle)))
				_exit(3);
			if (!requested_cycle)
				_exit(0);
			for (index = 0; index < sizeof(expected.first); index++)
				expected.first[index] =
					(uint8_t)(requested_cycle + index);
			for (index = 0; index < sizeof(expected.second); index++)
				expected.second[index] =
					(uint8_t)(0x40U + requested_cycle + index);
			for (index = 0; index < sizeof(expected.third); index++)
				expected.third[index] =
					(uint8_t)(0x80U + requested_cycle + index);
			capture_execute_target(
				(const uint8_t *)(uintptr_t)addresses.first_addr,
				expected.second,
					       expected.third + 4);
			if (write_exact(result_pipe[1], &expected,
					sizeof(expected)))
				_exit(4);
		}
	}

	close(address_pipe[1]);
	address_pipe[1] = -1;
	close(trigger_pipe[0]);
	trigger_pipe[0] = -1;
	close(result_pipe[1]);
	result_pipe[1] = -1;
	if (read_exact(address_pipe[0], &addresses, sizeof(addresses))) {
		ret = -EPIPE;
		goto cleanup;
	}
	fd = open_client_device(process_name);
	if (fd < 0)
		goto cleanup;
	ret = query_v2(fd, &query);
	if (ret || (query.features & required_features) != required_features) {
		ret = ret ? ret : -EOPNOTSUPP;
		fprintf(stderr, "atomic hit-memory feature unavailable\n");
		goto cleanup;
	}
	ret = begin_v2_session(fd, &session);
	if (!ret)
		ret = open_v2_target(fd, session.session_id, child, &target);
	if (!ret)
		ret = add_v2_capture_breakpoint(
			fd, session.session_id, target.target_id, child,
			addresses.execute_addr, HWBP_TYPE_X, 4, descriptors, 3, 28,
			&breakpoint_id);
	if (ret)
		goto cleanup;

	for (cycle = 1; cycle <= 100; cycle++) {
		struct hwbp_v2_get_capture_hits result;
		struct hwbp_hit_capture capture;
		struct capture_test_expected expected;
		struct pollfd waiter = {
			.fd = fd,
			.events = POLLIN | POLLERR,
		};
		int poll_ret;

		ret = control_v2_breakpoint(fd, HWBP_V2_BP_ENABLE,
					    session.session_id, breakpoint_id);
		if (ret)
			goto cleanup;
		if (write_exact(trigger_pipe[1], &cycle, sizeof(cycle))) {
			ret = -EPIPE;
			goto cleanup;
		}
		do {
			poll_ret = poll(&waiter, 1, 2000);
		} while (poll_ret < 0 && errno == EINTR);
		if (poll_ret <= 0) {
			ret = poll_ret ? -errno : -ETIMEDOUT;
			goto cleanup;
		}
		memset(&capture, 0xa5, sizeof(capture));
		memset(&result, 0, sizeof(result));
		ret = get_v2_capture_hits(fd, session.session_id,
					  breakpoint_id, previous_sequence,
					  &capture, 1, &result);
		if (ret)
			goto cleanup;
		if (read_exact(result_pipe[0], &expected, sizeof(expected))) {
			ret = -EPIPE;
			goto cleanup;
		}
		if (result.count != 1 || result.next_sequence != cycle ||
		    result.dropped || capture.hit.sequence != previous_sequence + 1 ||
		    !capture_hit_matches(&capture, breakpoint_id, child, &addresses,
					 &expected, cycle)) {
			fprintf(stderr, "capture mismatch at cycle %" PRIu32 "\n",
				cycle);
			ret = -EPROTO;
			goto cleanup;
		}
		previous_sequence = capture.hit.sequence;
	}

	ret = control_v2_breakpoint(fd, HWBP_V2_BP_CLEAR,
				    session.session_id, breakpoint_id);
	if (ret)
		goto cleanup;
	ret = control_v2_breakpoint(fd, HWBP_V2_BP_ENABLE,
				    session.session_id, breakpoint_id);
	if (ret != -ENOENT) {
		fprintf(stderr, "cleared breakpoint enable returned %d\n", ret);
		ret = -EPROTO;
		goto cleanup;
	}
	breakpoint_id = 0;
	ret = 0;
	puts("selftest-capture-v2: PASS 100 atomic one-shot hits");

cleanup:
	if (fd >= 0 && breakpoint_id && session.session_id)
		(void)control_v2_breakpoint(fd, HWBP_V2_BP_CLEAR,
					    session.session_id, breakpoint_id);
	if (fd >= 0 && target.target_id)
		(void)close_v2_target(fd, &target);
	if (fd >= 0 && session.session_id)
		(void)revoke_v2_session(fd, session.session_id);
	if (fd >= 0)
		close(fd);
	if (trigger_pipe[1] >= 0) {
		uint32_t stop = 0;

		(void)write_exact(trigger_pipe[1], &stop, sizeof(stop));
	}
	if (address_pipe[0] >= 0)
		close(address_pipe[0]);
	if (address_pipe[1] >= 0)
		close(address_pipe[1]);
	if (trigger_pipe[0] >= 0)
		close(trigger_pipe[0]);
	if (trigger_pipe[1] >= 0)
		close(trigger_pipe[1]);
	if (result_pipe[0] >= 0)
		close(result_pipe[0]);
	if (result_pipe[1] >= 0)
		close(result_pipe[1]);
	if (child > 0) {
		if (ret)
			(void)kill(child, SIGKILL);
		if (waitpid(child, &status, 0) < 0 && errno != ECHILD)
			perror("waitpid");
	}
	return ret ? 1 : 0;
}

static int selftest_target_v2_command(const char *process_name)
{
	const uint64_t required_features =
		HWBP_V2_FEATURE_SESSION | HWBP_V2_FEATURE_MEM_BATCH_READ |
		HWBP_V2_FEATURE_READ_ONLY_MEMORY |
		HWBP_V2_FEATURE_TARGET_IDENTITY;
	const uint64_t expected_value = UINT64_C(0x1122334455667788);
	struct hwbp_v2_target target = { 0 };
	struct hwbp_v2_session session = { 0 };
	struct hwbp_v2_query query;
	int address_pipe[2] = { -1, -1 };
	int exit_pipe[2] = { -1, -1 };
	siginfo_t child_info;
	uint64_t value = 0;
	uint64_t addr = 0;
	pid_t child = -1;
	int child_exited = 0;
	int status = 0;
	int fd = -1;
	int ret = -EIO;
	char byte = 'x';

	if (pipe(address_pipe) || pipe(exit_pipe)) {
		perror("pipe");
		goto cleanup;
	}
	child = fork();
	if (child < 0) {
		perror("fork");
		goto cleanup;
	}
	if (!child) {
		volatile uint64_t watched __attribute__((aligned(8))) =
			expected_value;
		uint64_t child_addr = (uint64_t)(uintptr_t)&watched;

		close(address_pipe[0]);
		close(exit_pipe[1]);
		if (write_exact(address_pipe[1], &child_addr,
				sizeof(child_addr)) ||
		    read_exact(exit_pipe[0], &byte, sizeof(byte)))
			_exit(2);
		__asm__ __volatile__("" : : "r"(watched) : "memory");
		_exit(0);
	}

	close(address_pipe[1]);
	address_pipe[1] = -1;
	close(exit_pipe[0]);
	exit_pipe[0] = -1;
	if (read_exact(address_pipe[0], &addr, sizeof(addr))) {
		fprintf(stderr, "failed to receive target address\n");
		goto cleanup;
	}
	fd = open_client_device(process_name);
	if (fd < 0)
		goto cleanup;
	ret = query_v2(fd, &query);
	if (ret || (query.features & required_features) != required_features ||
	    !query.max_targets) {
		fprintf(stderr, "required v2 target features unavailable\n");
		ret = ret ? ret : -EOPNOTSUPP;
		goto cleanup;
	}
	ret = begin_v2_session(fd, &session);
	if (!ret)
		ret = open_v2_target(fd, session.session_id, child, &target);
	if (!ret)
		ret = validate_v2_target(fd, &target);
	if (!ret)
		ret = read_v2_target(fd, &target, addr, &value, sizeof(value));
	if (ret || value != expected_value) {
		fprintf(stderr, "live target validation failed: %s (%d)\n",
			ret ? strerror(-ret) : "value mismatch", ret);
		ret = ret ? ret : -EPROTO;
		goto cleanup;
	}
	if (write_exact(exit_pipe[1], &byte, sizeof(byte))) {
		ret = -errno;
		goto cleanup;
	}
	close(exit_pipe[1]);
	exit_pipe[1] = -1;
	memset(&child_info, 0, sizeof(child_info));
	if (waitid(P_PID, (id_t)child, &child_info, WEXITED | WNOWAIT)) {
		ret = -errno;
		goto cleanup;
	}
	child_exited = 1;
	if (child_info.si_pid != child || child_info.si_code != CLD_EXITED ||
	    child_info.si_status != 0) {
		ret = -EPROTO;
		goto cleanup;
	}
	ret = validate_v2_target(fd, &target);
	if (ret != -ESTALE) {
		fprintf(stderr, "zombie target validate returned %d, expected %d\n",
			ret, -ESTALE);
		ret = ret ? ret : -EPROTO;
		goto cleanup;
	}
	ret = read_v2_target(fd, &target, addr, &value, sizeof(value));
	if (ret != -ESTALE) {
		fprintf(stderr, "zombie target read returned %d, expected %d\n",
			ret, -ESTALE);
		ret = ret ? ret : -EPROTO;
		goto cleanup;
	}
	ret = close_v2_target(fd, &target);
	if (ret)
		goto cleanup;
	target.target_id = 0;
	ret = 0;
	puts("selftest-target-v2: PASS live-read zombie-stale close");

cleanup:
	if (fd >= 0 && target.target_id) {
		int close_ret = close_v2_target(fd, &target);

		if (!ret && close_ret)
			ret = close_ret;
	}
	if (fd >= 0 && session.session_id) {
		int revoke_ret = revoke_v2_session(fd, session.session_id);

		if (!ret && revoke_ret)
			ret = revoke_ret;
	}
	if (fd >= 0)
		close(fd);
	if (address_pipe[0] >= 0)
		close(address_pipe[0]);
	if (address_pipe[1] >= 0)
		close(address_pipe[1]);
	if (exit_pipe[0] >= 0)
		close(exit_pipe[0]);
	if (exit_pipe[1] >= 0)
		close(exit_pipe[1]);
	if (child > 0) {
		if (!child_exited)
			(void)kill(child, SIGKILL);
		if (waitpid(child, &status, 0) < 0 && errno != ECHILD) {
			int wait_errno = errno;

			perror("waitpid");
			if (!ret)
				ret = -wait_errno;
		}
	}
	return ret ? 1 : 0;
}

static int batch_read_command(int pid, uint64_t addr, uint32_t size,
			      const char *process_name)
{
	const uint64_t required_features =
		HWBP_V2_FEATURE_SESSION | HWBP_V2_FEATURE_MEM_BATCH_READ |
		HWBP_V2_FEATURE_READ_ONLY_MEMORY;
	struct hwbp_v2_session session = { 0 };
	struct hwbp_v2_query query;
	struct hwbp_v2_mem_item item = {
		.addr = addr,
		.size = size,
	};
	uint8_t data[HWBP_V2_MEM_ITEM_MAX] = { 0 };
	int32_t status = 0;
	struct hwbp_v2_mem_batch request;
	unsigned int index;
	int fd;
	int ret;

	fd = open_client_device(process_name);
	if (fd < 0)
		return 1;
	ret = query_v2(fd, &query);
	if (ret || (query.features & required_features) != required_features) {
		fprintf(stderr, "required v2 memory features unavailable\n");
		ret = ret ? ret : -EOPNOTSUPP;
		goto cleanup;
	}
	ret = begin_v2_session(fd, &session);
	if (ret)
		goto cleanup;
	memset(&request, 0, sizeof(request));
	request.version = HWBP_V2_ABI_VERSION;
	request.pid = pid;
	request.session_id = session.session_id;
	request.items_ptr = (uint64_t)(uintptr_t)&item;
	request.data_ptr = (uint64_t)(uintptr_t)data;
	request.status_ptr = (uint64_t)(uintptr_t)&status;
	request.count = 1;
	request.data_capacity = size;
	if (ioctl(fd, HWBP_V2_MEM_BATCH_READ, &request) < 0) {
		ret = -errno;
		goto cleanup;
	}
	if (request.completed != 1 || status <= 0 ||
	    (uint32_t)status > size) {
		ret = -EPROTO;
		goto cleanup;
	}
	printf("read pid=%d addr=0x%016" PRIx64 " bytes=%" PRId32
	       " data=", pid, addr, status);
	for (index = 0; index < (uint32_t)status; index++)
		printf("%02x", data[index]);
	putchar('\n');
	ret = 0;

cleanup:
	if (session.session_id) {
		int revoke_ret = revoke_v2_session(fd, session.session_id);

		if (!ret && revoke_ret)
			ret = revoke_ret;
	}
	if (ret)
		fprintf(stderr, "v2 batch read failed: %s (%d)\n",
			strerror(-ret), ret);
	close(fd);
	return ret ? 1 : 0;
}

static void usage(const char *program)
{
	fprintf(stderr,
		"Usage:\n"
		"  %s [--name process-name] selftest\n"
		"  %s [--name process-name] selftest-v2\n"
		"  %s [--name process-name] selftest-capture-v2\n"
		"  %s [--name process-name] selftest-target-v2\n"
		"  %s [--name process-name] query\n"
		"  %s [--name process-name] batch-read <pid> <address> <size>\n"
		"  %s [--name process-name] capture <tid> <address> "
		"<r|w|rw|x> <len> [hit-count]\n",
		program, program, program, program, program, program, program);
}

int main(int argc, char **argv)
{
	const char *process_name = NULL;
	uint64_t addr;
	uint64_t parsed_len;
	uint32_t type;
	int argument = 1;
	int wanted_hits = 1;
	int tid;

	if (install_signal_handlers()) {
		perror("sigaction");
		return 1;
	}
	if (argc > 1 && !strcmp(argv[1], "--name")) {
		if (argc < 4 || !argv[2][0]) {
			usage(argv[0]);
			return 2;
		}
		process_name = argv[2];
		argument = 3;
	}
	if (argc - argument == 1 && !strcmp(argv[argument], "selftest"))
		return selftest_command(process_name);
	if (argc - argument == 1 && !strcmp(argv[argument], "selftest-v2"))
		return selftest_v2_command(process_name);
	if (argc - argument == 1 &&
	    !strcmp(argv[argument], "selftest-capture-v2"))
		return selftest_capture_v2_command(process_name);
	if (argc - argument == 1 &&
	    !strcmp(argv[argument], "selftest-target-v2"))
		return selftest_target_v2_command(process_name);
	if (argc - argument == 1 && !strcmp(argv[argument], "query"))
		return query_command(process_name);
	if (argc - argument == 4 && !strcmp(argv[argument], "batch-read") &&
	    !parse_positive_int(argv[argument + 1], &tid) &&
	    !parse_u64(argv[argument + 2], &addr) && addr &&
	    !parse_u64(argv[argument + 3], &parsed_len) && parsed_len &&
	    parsed_len <= HWBP_V2_MEM_ITEM_MAX)
		return batch_read_command(tid, addr, (uint32_t)parsed_len,
					  process_name);
	if ((argc - argument != 5 && argc - argument != 6) ||
	    strcmp(argv[argument], "capture") ||
	    parse_positive_int(argv[argument + 1], &tid) ||
	    parse_u64(argv[argument + 2], &addr) ||
	    parse_type(argv[argument + 3], &type) ||
	    parse_u64(argv[argument + 4], &parsed_len) ||
	    parsed_len > UINT32_MAX ||
	    (argc - argument == 6 &&
	     parse_positive_int(argv[argument + 5], &wanted_hits))) {
		usage(argv[0]);
		return 2;
	}
	return capture_command(tid, addr, type, (uint32_t)parsed_len,
			       wanted_hits, process_name);
}
