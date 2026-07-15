// SPDX-License-Identifier: GPL-2.0

#ifndef MEMBRIDGE_V2_COMMON_H
#define MEMBRIDGE_V2_COMMON_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "../membridge_protocol.h"

#define MEMBRIDGE_V2_CONTROL_MAGIC          0x4d425632U /* "MBV2" */
#define MEMBRIDGE_V2_CONTROL_VERSION        2U
#define MEMBRIDGE_V2_STATUS_SIZE            32U
#define MEMBRIDGE_V2_BOOTSTRAP_SIZE         80U
#define MEMBRIDGE_V2_NONCE_SIZE             16U
#define MEMBRIDGE_V2_RUNTIME_HEADER_SIZE    24U
#define MEMBRIDGE_V2_STARTUP_TIMEOUT_MS     5000
#define MEMBRIDGE_V2_CONTROL_TIMEOUT_MS     5000
#define MEMBRIDGE_V2_MAX_ERRNO              4095
#define MEMBRIDGE_V2_GATEWAY_CONTROL_FD     3

#define MEMBRIDGE_V2_WORKER_DOMAIN \
	"u:r:vendor_membridge_worker:s0"
#define MEMBRIDGE_V2_GATEWAY_DOMAIN \
	"u:r:vendor_membridge_gateway:s0"
#define MEMBRIDGE_V2_GATEWAY_PATH "/vendor/bin/membridge_gateway"
#define MEMBRIDGE_V2_TOKEN_PATH \
	"/data/vendor/membridge/membridge.token"
#define MEMBRIDGE_V2_INIT_SOCKET_NAME "membridge_v2"
#define MEMBRIDGE_V2_INIT_SOCKET_PATH "/dev/socket/membridge_v2"
#define MEMBRIDGE_V2_GATEWAY_UID 2918U
#define MEMBRIDGE_V2_PROXY_UID   2919U
#define MEMBRIDGE_V2_SOCKET_MODE 0600U

#ifdef MEMBRIDGE_V2_TESTING
/* Test binaries alone may use mutable fixtures below this root. */
#define MEMBRIDGE_V2_TRUSTED_ROOT "/data/adb/membridge"
#endif

#define MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE  8U
#define MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE  12U
#define MEMBRIDGE_V2_BATCH_RESPONSE_BASE_SIZE 4U
#define MEMBRIDGE_V2_BATCH_RESPONSE_ITEM_SIZE 8U
#define MEMBRIDGE_V2_BATCH_REQUEST_MAX_SIZE \
	(MEMBRIDGE_V2_BATCH_REQUEST_BASE_SIZE + \
	 MEMBRIDGE_MAX_BATCH * MEMBRIDGE_V2_BATCH_REQUEST_ITEM_SIZE)
#define MEMBRIDGE_V2_BATCH_RESPONSE_MAX_SIZE \
	(MEMBRIDGE_V2_BATCH_RESPONSE_BASE_SIZE + \
	 MEMBRIDGE_MAX_BATCH * \
	 (MEMBRIDGE_V2_BATCH_RESPONSE_ITEM_SIZE + MEMBRIDGE_MAX_READ_SIZE))
#define MEMBRIDGE_V2_RUNTIME_REQUEST_MAX_SIZE \
	(MEMBRIDGE_V2_RUNTIME_HEADER_SIZE + MEMBRIDGE_V2_BATCH_REQUEST_MAX_SIZE)
#define MEMBRIDGE_V2_RUNTIME_RESPONSE_MAX_SIZE \
	(MEMBRIDGE_V2_RUNTIME_HEADER_SIZE + MEMBRIDGE_V2_BATCH_RESPONSE_MAX_SIZE)

enum membridge_v2_control_type {
	MEMBRIDGE_V2_EXEC_READY = 1,
	MEMBRIDGE_V2_BOOTSTRAP = 2,
	MEMBRIDGE_V2_FINAL_READY = 3,
	MEMBRIDGE_V2_BATCH_REQUEST = 4,
	MEMBRIDGE_V2_BATCH_RESPONSE = 5,
};

enum membridge_v2_bootstrap_flag {
	MEMBRIDGE_V2_FLAG_UNIX_LISTENER = 1U << 0,
	MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST = 1U << 1,
};

#define MEMBRIDGE_V2_KNOWN_BOOTSTRAP_FLAGS \
	(MEMBRIDGE_V2_FLAG_UNIX_LISTENER | \
	 MEMBRIDGE_V2_FLAG_ALLOW_SHARED_UID_TEST)

#define MEMBRIDGE_V2_REQUIRED_CAPABILITIES \
	(MEMBRIDGE_CAP_BATCH_IOCTL | MEMBRIDGE_CAP_LOCAL_ONLY | \
	 MEMBRIDGE_CAP_PRIVILEGE_SPLIT | MEMBRIDGE_CAP_SESSION_GATE | \
	 MEMBRIDGE_CAP_UNIX_UPSTREAM)
#define MEMBRIDGE_V2_KNOWN_CAPABILITIES MEMBRIDGE_V2_REQUIRED_CAPABILITIES

struct membridge_v2_peer_cred {
	pid_t pid;
	uid_t uid;
	gid_t gid;
};

/*
 * Bootstrap wire layout, all integers in network byte order:
 *   0..31  control metadata, including two reserved zero bytes at 30..31
 *  32..47  random startup nonce
 *  48..79  authentication token
 */
struct membridge_v2_bootstrap {
	pid_t worker_pid;
	uid_t gateway_uid;
	uid_t proxy_uid;
	uint32_t flags;
	uint32_t capabilities;
	uint16_t port;
	uint8_t nonce[MEMBRIDGE_V2_NONCE_SIZE];
	uint8_t token[MEMBRIDGE_TOKEN_SIZE];
};

struct membridge_v2_runtime_header {
	uint16_t type;
	uint32_t request_id;
	uint32_t payload_size;
	int32_t status;
};

extern volatile sig_atomic_t membridge_v2_stop_requested;
extern volatile sig_atomic_t membridge_v2_interrupt_fd;

void membridge_v2_wipe(void *data, size_t size);
int membridge_v2_bytes_are_zero(const uint8_t *data, size_t size);
int membridge_v2_install_signal_handlers(void);
int membridge_v2_write_stream(int fd, const void *data, size_t size);
int membridge_v2_read_stream_exact(int fd, void *data, size_t size);
int membridge_v2_fill_random(void *data, size_t size);
int membridge_v2_constant_time_equal(const uint8_t *left,
				     const uint8_t *right, size_t size);

int membridge_v2_enable_passcred(int fd);
int membridge_v2_get_peer_credentials(
	int fd, struct membridge_v2_peer_cred *credentials);
int membridge_v2_peer_matches(const struct membridge_v2_peer_cred *credentials,
			      pid_t pid, uid_t uid, gid_t gid);
int membridge_v2_send_packet(int fd, const void *packet, size_t size);
int membridge_v2_send_packet_with_fd(int fd, const void *packet, size_t size,
				     int passed_fd);
ssize_t membridge_v2_recv_packet(int fd, void *packet, size_t capacity,
				 int timeout_ms,
				 struct membridge_v2_peer_cred *credentials);
ssize_t membridge_v2_recv_packet_with_fd(
	int fd, void *packet, size_t capacity, int timeout_ms,
	struct membridge_v2_peer_cred *credentials, int *received_fd);

int membridge_v2_send_status(int fd, uint16_t type, int32_t status,
			     pid_t pid,
			     const uint8_t nonce[MEMBRIDGE_V2_NONCE_SIZE]);
int membridge_v2_receive_status(int fd, uint16_t expected_type,
				int timeout_ms, pid_t expected_pid,
				uid_t expected_uid, gid_t expected_gid,
				const uint8_t expected_nonce[MEMBRIDGE_V2_NONCE_SIZE],
				int32_t *status);

void membridge_v2_encode_bootstrap(
	uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE],
	const struct membridge_v2_bootstrap *bootstrap);
int membridge_v2_decode_bootstrap(
	const uint8_t packet[MEMBRIDGE_V2_BOOTSTRAP_SIZE],
	struct membridge_v2_bootstrap *bootstrap);

void membridge_v2_encode_runtime_header(
	uint8_t packet[MEMBRIDGE_V2_RUNTIME_HEADER_SIZE], uint16_t type,
	uint32_t request_id, uint32_t payload_size, int32_t status);
int membridge_v2_decode_runtime_header(
	const uint8_t *packet, size_t packet_size, uint16_t expected_type,
	struct membridge_v2_runtime_header *header);

int membridge_v2_set_cloexec(int fd, int enabled);
int membridge_v2_prepare_null_stdio(void);
int membridge_v2_verify_null_stdio(int expect_cloexec);
int membridge_v2_harden_null_stdio(void);
int membridge_v2_prepare_gateway_exec_fds(int control_fd);
#ifdef MEMBRIDGE_V2_TESTING
int membridge_v2_validate_trusted_path(const char *path);
#endif
int membridge_v2_close_fds_except(const int *kept_fds, size_t kept_count);
int membridge_v2_verify_only_fds(const int *allowed_fds,
				 size_t allowed_count);
int membridge_v2_validate_seqpacket_fd(int fd);
int membridge_v2_validate_listener_fd(int fd, const char *expected_path,
				      uid_t expected_owner, gid_t expected_group,
				      mode_t expected_mode, int expected_accepting);
int membridge_v2_adopt_init_socket(const char *socket_name,
				   const char *expected_path,
				   uid_t expected_owner, gid_t expected_group,
				   mode_t expected_mode, int *listener_fd);
int membridge_v2_activate_listener(int fd, const char *expected_path,
				   uid_t expected_owner, gid_t expected_group,
				   mode_t expected_mode);
int membridge_v2_validate_selinux(const char *expected_domain,
				  int allow_unconfined_test);
int membridge_v2_restrict_worker_capabilities(void);
int membridge_v2_validate_worker_capability_status_text(const char *status);
int membridge_v2_drop_gateway_privileges(uid_t expected_uid,
					 pid_t worker_pid);
int membridge_v2_validate_process_status_text(const char *status,
					      uid_t expected_uid,
					      gid_t expected_gid);
int membridge_v2_verify_privilege_drop(uid_t expected_uid,
				       pid_t worker_pid);
int membridge_v2_verify_peer_process(pid_t pid, uid_t expected_uid,
				     gid_t expected_gid,
				     const char *expected_domain,
				     int allow_unconfined_test);

int membridge_v2_parse_fd(const char *text, int *value);
int membridge_v2_parse_uid(const char *text, uid_t *value);
int membridge_v2_parse_pid(const char *text, pid_t *value);

#endif
