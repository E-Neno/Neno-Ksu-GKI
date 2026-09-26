/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef HWBP_UAPI_H
#define HWBP_UAPI_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define HWBP_ABI_VERSION        1U
#define HWBP_DEVICE_NAME        "hwbp"
#define HWBP_DEVICE_PATH        "/dev/hwbp"
#define HWBP_MAX_HITS_PER_READ  64U

/*
 * ABI v2 keeps the raw v1 breakpoint operations below intact and adds a
 * formally encoded, session-gated interface for the long-running broker.
 * Memory access is deliberately read-only.
 */
#define HWBP_V2_ABI_VERSION             2U
#define HWBP_V2_IOC_MAGIC               'H'
#define HWBP_V2_MAX_TARGETS             16U
#define HWBP_V2_MAX_BREAKPOINTS         16U
#define HWBP_V2_HIT_CAPACITY            128U
#define HWBP_V2_MAX_HITS_PER_READ       64U
#define HWBP_V2_MEM_BATCH_MAX           128U
#define HWBP_V2_MEM_ITEM_MAX            256U
#define HWBP_V2_MEM_BATCH_DATA_MAX      \
	(HWBP_V2_MEM_BATCH_MAX * HWBP_V2_MEM_ITEM_MAX)
#define HWBP_V2_PROCESS_NAME_MAX        16U
#define HWBP_V2_PROCESS_DISCOVER_MAX    16U
#define HWBP_V2_MAP_DISCOVER_MAX         128U
#define HWBP_V2_MAP_NAME_MAX             64U
#define HWBP_V2_CAPTURE_VERSION           1U
#define HWBP_V2_CAPTURE_HIT_VERSION       2U
#define HWBP_V2_CAPTURE_MAX_ITEMS         8U
#define HWBP_V2_CAPTURE_ITEM_MAX          256U
#define HWBP_V2_CAPTURE_DATA_MAX          512U
#define HWBP_V2_CAPTURE_REG_SP            31U
#define HWBP_V2_CAPTURE_REG_PC            32U
#define HWBP_V2_SAMPLE_RECORD_VERSION      1U
#define HWBP_V2_SAMPLE_PERIOD_MIN_NS       100000ULL
#define HWBP_V2_SAMPLE_PERIOD_MAX_NS       100000000ULL
#define HWBP_V2_OBSERVER_RECORD_VERSION     1U
#define HWBP_V2_OBSERVER_RECORD_VERSION_STACK 2U
#define HWBP_V2_OBSERVER_RECORD_SIZE_V1     392U
#define HWBP_V2_OBSERVER_RECORD_SIZE_V2     416U
#define HWBP_V2_OBSERVER_CAPACITY           256U
#define HWBP_V2_OBSERVER_X2_SIZE            12U
#define HWBP_V2_OBSERVER_STACK_DATA_MAX     16U
#define HWBP_V2_OBSERVER_STACK_OFFSET_MAX   0x1000U
#define HWBP_V2_OBSERVER_CONFIG_F_TID_FILTER       0x00000001U
#define HWBP_V2_OBSERVER_CONFIG_F_CONFIGURED_RANGE 0x00000002U
#define HWBP_V2_OBSERVER_CONFIG_F_TRIGGER_RANGE    0x00000004U
#define HWBP_V2_OBSERVER_CONFIG_F_STACK_CAPTURE    0x00000008U
#define HWBP_V2_OBSERVER_F_USER_MODE        0x00000001U
#define HWBP_V2_OBSERVER_F_X2_CAPTURED      0x00000002U
#define HWBP_V2_OBSERVER_F_SP_CAPTURED      0x00000004U
#define HWBP_V2_SESSION_MIN_LEASE_MS     1000U
#define HWBP_V2_SESSION_DEFAULT_LEASE_MS 10000U
#define HWBP_V2_SESSION_MAX_LEASE_MS     30000U

/*
 * Batch read mode, carried in the low bit of hwbp_v2_mem_batch.flags.
 * MODE 0 is the historic remote read. MODE 1 is an opt-in, conservative
 * page-resident read: it never fault-ins and never falls back to mode 0.
 * Only the low bit is defined; every other bit must be zero.
 */
#define HWBP_V2_MEM_READ_MODE_ACCESS_REMOTE_VM 0U
#define HWBP_V2_MEM_READ_MODE_FOLLOW_PAGE      1U
#define HWBP_V2_MEM_READ_MODE_MASK             0x1U

#define HWBP_V2_FEATURE_SESSION          (1ULL << 0)
#define HWBP_V2_FEATURE_MEM_BATCH_READ   (1ULL << 1)
#define HWBP_V2_FEATURE_BP_CONTROL       (1ULL << 2)
#define HWBP_V2_FEATURE_HIT_CAPTURE      (1ULL << 3)
#define HWBP_V2_FEATURE_LEASE_CLEAR_ALL  (1ULL << 4)
#define HWBP_V2_FEATURE_READ_ONLY_MEMORY (1ULL << 5)
#define HWBP_V2_FEATURE_HIT_POLL         (1ULL << 6)
#define HWBP_V2_FEATURE_TARGET_IDENTITY  (1ULL << 7)
#define HWBP_V2_FEATURE_READ_DISCOVERY   (1ULL << 8)
#define HWBP_V2_FEATURE_ATOMIC_HIT_MEMORY (1ULL << 9)
#define HWBP_V2_FEATURE_SOFTWARE_SAMPLING (1ULL << 10)
#define HWBP_V2_FEATURE_PTRACE_OBSERVER   (1ULL << 11)
#define HWBP_V2_FEATURE_OBSERVER_STACK_CAPTURE (1ULL << 12)
#define HWBP_V2_FEATURE_MEM_FOLLOW_PAGE  (1ULL << 13)
#define HWBP_V2_BASE_FEATURES \
	(HWBP_V2_FEATURE_SESSION | HWBP_V2_FEATURE_BP_CONTROL | \
	 HWBP_V2_FEATURE_HIT_CAPTURE | HWBP_V2_FEATURE_LEASE_CLEAR_ALL | \
	 HWBP_V2_FEATURE_HIT_POLL | HWBP_V2_FEATURE_TARGET_IDENTITY)
#define HWBP_V2_MEM_FEATURES \
	(HWBP_V2_FEATURE_MEM_BATCH_READ | HWBP_V2_FEATURE_READ_ONLY_MEMORY)
#define HWBP_V2_DISCOVERY_FEATURES \
	(HWBP_V2_FEATURE_READ_DISCOVERY)
#define HWBP_V2_REQUIRED_FEATURES \
	(HWBP_V2_BASE_FEATURES | HWBP_V2_MEM_FEATURES)
#define HWBP_V2_FEATURES \
	(HWBP_V2_REQUIRED_FEATURES | \
	 HWBP_V2_DISCOVERY_FEATURES | HWBP_V2_FEATURE_ATOMIC_HIT_MEMORY)

#define HWBP_V2_MAP_F_READ       0x00000001U
#define HWBP_V2_MAP_F_WRITE      0x00000002U
#define HWBP_V2_MAP_F_EXEC       0x00000004U
#define HWBP_V2_MAP_F_SHARED     0x00000008U
#define HWBP_V2_MAP_F_FILE       0x00000010U
#define HWBP_V2_MAP_RESULT_MORE  0x00000001U

/* Raw operation values retained from the supplied interface specification. */
#define HWBP_OP_ADD       0x804U
#define HWBP_OP_GET_HITS  0x805U
#define HWBP_OP_ENABLE    0x806U
#define HWBP_OP_CLEAR     0x807U
#define HWBP_OP_DISABLE   0x809U

enum hwbp_type {
	HWBP_TYPE_R = 1,
	HWBP_TYPE_W = 2,
	HWBP_TYPE_RW = 3,
	HWBP_TYPE_X = 4,
};

enum hwbp_v2_capture_mode {
	HWBP_V2_CAPTURE_ABSOLUTE = 1,
	HWBP_V2_CAPTURE_REGISTER = 2,
};

#define HWBP_HIT_F_USER_MODE     0x00000001U
#define HWBP_HIT_F_AUTO_DISABLED 0x00000002U

#define HWBP_V2_SAMPLE_CONFIG_F_PC_FILTER 0x00000001U
#define HWBP_V2_SAMPLE_F_USER_MODE        0x00000001U
#define HWBP_V2_SAMPLE_F_PC_FILTER_MATCH  0x00000002U

struct hwbp_registers {
	__u64 regs[31];
	__u64 sp;
	__u64 pc;
	__u64 pstate;
	__u64 orig_x0;
	__s32 syscallno;
	__u32 reserved;
};

struct hwbp_hit {
	__u32 version;
	__u32 breakpoint_id;
	__u64 sequence;
	__u64 timestamp_ns;
	__u64 configured_addr;
	__u64 trigger_addr;
	__s32 tgid;
	__s32 tid;
	__u32 cpu;
	__u32 type;
	__u32 len;
	__u32 flags;
	struct hwbp_registers registers;
};

struct hwbp_v2_capture_descriptor {
	__u32 mode;                      /* enum hwbp_v2_capture_mode */
	__u32 reg;                       /* X0-X30, SP=31, PC=32 */
	__u64 address;                   /* absolute mode only */
	__s64 offset;                    /* register mode only */
	__u32 size;                      /* 1..HWBP_V2_CAPTURE_ITEM_MAX */
	__u32 reserved;                  /* must be zero */
};

struct hwbp_v2_capture_result {
	__u64 address;                   /* resolved address for this hit */
	__u32 requested_size;
	__s32 status;                    /* bytes captured or negative errno */
	__u32 data_offset;               /* offset into capture_data */
	__u32 data_size;                 /* zero on failure */
};

struct hwbp_hit_capture {
	struct hwbp_hit hit;             /* hit.version = CAPTURE_HIT_VERSION */
	__u32 capture_version;           /* HWBP_V2_CAPTURE_VERSION */
	__u16 capture_count;
	__u16 capture_flags;             /* must be zero */
	__u32 capture_data_size;         /* configured packed byte capacity */
	__u32 reserved;
	struct hwbp_v2_capture_result captures[HWBP_V2_CAPTURE_MAX_ITEMS];
	__u8 capture_data[HWBP_V2_CAPTURE_DATA_MAX];
};

struct hwbp_v2_sample_record {
	__u32 version;                  /* HWBP_V2_SAMPLE_RECORD_VERSION */
	__u32 sampler_id;
	__u64 sequence;
	__u64 timestamp_ns;
	__s32 tgid;
	__s32 tid;
	__u32 cpu;
	__u32 flags;                   /* HWBP_V2_SAMPLE_F_* */
	struct hwbp_registers registers;
};

/* A passive record emitted from an already-existing ptrace HWBP exception. */
struct hwbp_v2_observer_record {
	__u32 version;
	__u32 flags;
	__u64 sequence;
	__u64 timestamp_ns;
	__u64 configured_addr;
	__u64 trigger_addr;
	__s32 tgid;
	__s32 tid;
	__u32 cpu;
	__u32 type;
	__u32 len;
	__u32 reserved0;
	__u64 starttime;
	__u64 x2_address;
	__s32 x2_status;
	__u32 x2_size;
	struct hwbp_registers registers;
	__u8 x2_data[HWBP_V2_OBSERVER_X2_SIZE];
	__u32 reserved1;
	/* Version 2 (stack capture) trailing fields; zero in version 1. */
	__u8 sp_data[HWBP_V2_OBSERVER_STACK_DATA_MAX];
	__s32 sp_status;
	__u32 sp_size;
};

struct hwbp_config {
	__u32 version;
	__u32 breakpoint_id; /* output from HWBP_OP_ADD */
	__s32 tid;           /* exact target thread ID */
	__u32 type;
	__u64 addr;
	__u32 len;
	__u32 flags;         /* must be zero */
};

struct hwbp_control {
	__u32 version;
	__u32 breakpoint_id;
	__u32 flags;         /* must be zero */
	__u32 reserved;      /* must be zero */
};

struct hwbp_get_hits {
	__u32 version;
	__u32 breakpoint_id;
	__u64 after_sequence;
	__u64 out_ptr;
	__u32 capacity;
	__u32 count;         /* output */
	__u32 flags;         /* must be zero */
	__u32 reserved;      /* must be zero */
	__u64 next_sequence; /* output: sequence of the last returned hit */
	__u64 oldest_sequence;
	__u64 dropped;
};

struct hwbp_v2_query {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 size;                     /* in/out: sizeof(this structure) */
	__u64 features;                 /* out: HWBP_V2_FEATURE_* */
	__u32 max_breakpoints;          /* out */
	__u32 hit_capacity;             /* out: records per breakpoint */
	__u32 max_hits_per_read;        /* out */
	__u32 max_batch_items;          /* out */
	__u32 max_item_size;            /* out */
	__u32 max_batch_data;           /* out */
	__u32 min_lease_ms;             /* out */
	__u32 default_lease_ms;         /* out */
	__u32 max_lease_ms;             /* out */
	__u32 hit_record_version;       /* out: struct hwbp_hit version */
	__u32 flags;                    /* in: must be zero */
	__u32 max_targets;              /* out */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_session {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 lease_ms;                 /* in/out: zero requests default */
	__u64 session_id;               /* in/out: zero only for BEGIN */
	__u64 expires_at_boottime_ns;   /* out: must be zero on input */
	__u64 flags;                    /* in: must be zero */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_target {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__s32 pid;                      /* in: target thread-group leader */
	__u64 session_id;               /* in: active session */
	__u64 target_id;                /* out on OPEN; in otherwise */
	__u64 expected_starttime;       /* in: zero accepts current identity */
	__u64 starttime;                /* out: /proc/<pid>/stat field 22 */
	__u32 flags;                    /* in: must be zero */
	__u32 reserved0;                /* in: must be zero */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_bp_config {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 breakpoint_id;            /* out from BP_ADD */
	__u64 session_id;               /* in: active session */
	__s32 tid;                      /* in: exact target thread ID */
	__u32 type;                     /* in: enum hwbp_type */
	__u64 addr;                     /* in */
	__u32 len;                      /* in */
	__u32 flags;                    /* in: must be zero */
	__u64 target_id;                /* in: zero keeps legacy local behavior */
	__u64 reserved;                 /* in: must be zero */
};

struct hwbp_v2_bp_capture_config {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 size;                     /* in: sizeof(this structure) */
	__u32 breakpoint_id;            /* out from BP_ADD_CAPTURE */
	__u32 capture_version;           /* in: HWBP_V2_CAPTURE_VERSION */
	__u64 session_id;               /* in: active session */
	__u64 target_id;                /* in: session-owned target */
	__s32 tid;                      /* in: exact target thread ID */
	__u32 type;                     /* in: enum hwbp_type */
	__u64 addr;                     /* in: breakpoint address */
	__u32 len;                      /* in: breakpoint length */
	__u32 flags;                    /* in: must be zero */
	__u64 descriptors_ptr;          /* in: capture_descriptor[] */
	__u32 descriptor_count;         /* in: 1..CAPTURE_MAX_ITEMS */
	__u32 capture_data_size;        /* in: packed requested byte total */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_bp_control {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 breakpoint_id;            /* in: CLEAR uses zero for all */
	__u64 session_id;               /* in: active session */
	__u32 flags;                    /* in: must be zero */
	__u32 reserved0;                /* in: must be zero */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_sample_config {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 size;                     /* in: sizeof(this structure) */
	__u32 sampler_id;               /* out from SAMPLE_ADD */
	__s32 tid;                      /* in: exact target thread ID */
	__u64 session_id;               /* in: active session */
	__u64 target_id;                /* in: session-owned target */
	__u64 period_ns;                /* in: task CPU time between samples */
	__u64 pc_start;                 /* in: inclusive when PC filter set */
	__u64 pc_end;                   /* in: exclusive when PC filter set */
	__u32 flags;                    /* in: SAMPLE_CONFIG_F_* */
	__u32 reserved0;                /* in: must be zero */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_sample_control {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 sampler_id;               /* in: CLEAR uses zero for all samplers */
	__u64 session_id;               /* in: active session */
	__u32 flags;                    /* in: must be zero */
	__u32 reserved0;                /* in: must be zero */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_get_samples {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 sampler_id;               /* in */
	__u64 session_id;               /* in: active session */
	__u64 after_sequence;           /* in */
	__u64 out_ptr;                  /* in: sample_record[] */
	__u32 capacity;                 /* in */
	__u32 count;                    /* out: must be zero on input */
	__u32 record_version;           /* in/out: SAMPLE_RECORD_VERSION */
	__u32 record_size;              /* in/out: sizeof(sample_record) */
	__u32 flags;                    /* in: must be zero */
	__u32 reserved0;                /* in: must be zero */
	__u64 next_sequence;            /* out: must be zero on input */
	__u64 oldest_sequence;          /* out: must be zero on input */
	__u64 dropped;                  /* out: must be zero on input */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_observer_config {
	__u32 version;
	__u32 size;
	__u32 observer_id;
	__s32 pid;
	__s32 tid;
	__u32 flags;
	__u64 session_id;
	__u64 target_id;
	__u64 expected_starttime;
	__u64 configured_start;
	__u64 configured_end;
	__u64 trigger_start;
	__u64 trigger_end;
	__u32 stack_offset;
	__u32 stack_size;
	__u64 reserved;
};

struct hwbp_v2_observer_control {
	__u32 version;
	__u32 observer_id; /* CLEAR accepts zero for all */
	__u64 session_id;
	__u32 flags;
	__u32 reserved0;
	__u64 reserved[2];
};

struct hwbp_v2_get_observer {
	__u32 version;
	__u32 observer_id;
	__u64 session_id;
	__u64 after_sequence;
	__u64 out_ptr;
	__u32 capacity;
	__u32 count;
	__u32 record_version;
	__u32 record_size;
	__u32 flags;
	__u32 reserved0;
	__u64 next_sequence;
	__u64 oldest_sequence;
	__u64 dropped;
	__u64 reserved[2];
};

struct hwbp_v2_get_hits {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 breakpoint_id;            /* in */
	__u64 session_id;               /* in: active session */
	__u64 after_sequence;           /* in */
	__u64 out_ptr;                  /* in: struct hwbp_hit[] */
	__u32 capacity;                 /* in */
	__u32 count;                    /* out: must be zero on input */
	__u32 flags;                    /* in: must be zero */
	__u32 reserved0;                /* in: must be zero */
	__u64 next_sequence;            /* out: must be zero on input */
	__u64 oldest_sequence;          /* out: must be zero on input */
	__u64 dropped;                  /* out: must be zero on input */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_get_capture_hits {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 breakpoint_id;            /* in */
	__u64 session_id;               /* in: active session */
	__u64 after_sequence;           /* in */
	__u64 out_ptr;                  /* in: struct hwbp_hit_capture[] */
	__u32 capacity;                 /* in */
	__u32 count;                    /* out: must be zero on input */
	__u32 record_version;           /* in/out: CAPTURE_HIT_VERSION */
	__u32 record_size;              /* in/out: sizeof(hwbp_hit_capture) */
	__u32 flags;                    /* in: must be zero */
	__u32 reserved0;                /* in: must be zero */
	__u64 next_sequence;            /* out: must be zero on input */
	__u64 oldest_sequence;          /* out: must be zero on input */
	__u64 dropped;                  /* out: must be zero on input */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_mem_item {
	__u64 addr;                     /* in: target virtual address */
	__u32 size;                     /* in: 1..HWBP_V2_MEM_ITEM_MAX */
	__u32 data_offset;              /* in: offset into data_ptr */
};

struct hwbp_v2_mem_batch {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__s32 pid;                      /* in: target thread-group leader */
	__u64 session_id;               /* in: active session */
	__u64 items_ptr;                /* in: struct hwbp_v2_mem_item[] */
	__u64 data_ptr;                 /* out: byte buffer */
	__u64 status_ptr;               /* out: __s32[count] */
	__u32 count;                    /* in: 1..HWBP_V2_MEM_BATCH_MAX */
	__u32 data_capacity;            /* in: <= MEM_BATCH_DATA_MAX */
	__u32 completed;                /* out: must be zero on input */
	__u32 flags;                    /* in: HWBP_V2_MEM_READ_MODE_*, out: validated */
	__u64 target_id;                /* in: zero keeps legacy local behavior */
	__u64 reserved;                 /* in: must be zero */
};

struct hwbp_v2_process_record {
	__s32 pid;                      /* out: thread-group leader */
	__u32 reserved0;                /* out: zero */
	__u64 starttime;                /* out: /proc/<pid>/stat field 22 */
	char comm[HWBP_V2_PROCESS_NAME_MAX]; /* out: exact task comm */
};

struct hwbp_v2_process_query {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 capacity;                 /* in: 1..HWBP_V2_PROCESS_DISCOVER_MAX */
	__u64 session_id;               /* in: active session */
	char comm[HWBP_V2_PROCESS_NAME_MAX]; /* in: exact NUL-terminated name */
	__u64 records_ptr;              /* in: struct hwbp_v2_process_record[] */
	__u32 count;                    /* out: must be zero on input */
	__u32 flags;                    /* in/out: zero */
	__u64 reserved[2];              /* in: must be zero */
};

struct hwbp_v2_map_record {
	__u64 start;                    /* out: inclusive virtual address */
	__u64 end;                      /* out: exclusive virtual address */
	__u64 file_offset;              /* out: zero for anonymous mappings */
	__u32 flags;                    /* out: HWBP_V2_MAP_F_* */
	__u16 name_length;              /* out: bytes in name, excluding NUL */
	__u16 reserved0;                /* out: zero */
	char name[HWBP_V2_MAP_NAME_MAX]; /* out: file basename when available */
};

struct hwbp_v2_map_query {
	__u32 version;                  /* in: HWBP_V2_ABI_VERSION */
	__u32 capacity;                 /* in: 1..HWBP_V2_MAP_DISCOVER_MAX */
	__u64 session_id;               /* in: active session */
	__u64 target_id;                /* in: session-owned target */
	__u64 after_start;              /* in: return mappings after this start */
	__u64 records_ptr;              /* in: struct hwbp_v2_map_record[] */
	__u64 next_after_start;         /* out: resume token or zero */
	__u32 count;                    /* out: must be zero on input */
	__u32 flags;                    /* in/out: HWBP_V2_MAP_RESULT_* */
	__u64 reserved[2];              /* in: must be zero */
};

#define HWBP_V2_QUERY \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x20, struct hwbp_v2_query)
#define HWBP_V2_SESSION_BEGIN \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x21, struct hwbp_v2_session)
#define HWBP_V2_SESSION_RENEW \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x22, struct hwbp_v2_session)
#define HWBP_V2_SESSION_REVOKE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x23, struct hwbp_v2_session)
#define HWBP_V2_MEM_BATCH_READ \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x24, struct hwbp_v2_mem_batch)
#define HWBP_V2_TARGET_OPEN \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x25, struct hwbp_v2_target)
#define HWBP_V2_TARGET_VALIDATE \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x26, struct hwbp_v2_target)
#define HWBP_V2_TARGET_CLOSE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x27, struct hwbp_v2_target)
#define HWBP_V2_PROCESS_FIND \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x28, struct hwbp_v2_process_query)
#define HWBP_V2_TARGET_MAPS \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x29, struct hwbp_v2_map_query)
#define HWBP_V2_BP_ADD \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x30, struct hwbp_v2_bp_config)
#define HWBP_V2_BP_ENABLE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x31, struct hwbp_v2_bp_control)
#define HWBP_V2_BP_DISABLE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x32, struct hwbp_v2_bp_control)
#define HWBP_V2_BP_CLEAR \
	_IOW(HWBP_V2_IOC_MAGIC, 0x33, struct hwbp_v2_bp_control)
#define HWBP_V2_BP_GET_HITS \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x34, struct hwbp_v2_get_hits)
#define HWBP_V2_BP_ADD_CAPTURE \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x35, struct hwbp_v2_bp_capture_config)
#define HWBP_V2_BP_GET_CAPTURE_HITS \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x36, struct hwbp_v2_get_capture_hits)
#define HWBP_V2_SAMPLE_ADD \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x40, struct hwbp_v2_sample_config)
#define HWBP_V2_SAMPLE_ENABLE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x41, struct hwbp_v2_sample_control)
#define HWBP_V2_SAMPLE_DISABLE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x42, struct hwbp_v2_sample_control)
#define HWBP_V2_SAMPLE_CLEAR \
	_IOW(HWBP_V2_IOC_MAGIC, 0x43, struct hwbp_v2_sample_control)
#define HWBP_V2_SAMPLE_GET \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x44, struct hwbp_v2_get_samples)
#define HWBP_V2_OBSERVER_ADD \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x50, struct hwbp_v2_observer_config)
#define HWBP_V2_OBSERVER_ENABLE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x51, struct hwbp_v2_observer_control)
#define HWBP_V2_OBSERVER_DISABLE \
	_IOW(HWBP_V2_IOC_MAGIC, 0x52, struct hwbp_v2_observer_control)
#define HWBP_V2_OBSERVER_CLEAR \
	_IOW(HWBP_V2_IOC_MAGIC, 0x53, struct hwbp_v2_observer_control)
#define HWBP_V2_OBSERVER_GET \
	_IOWR(HWBP_V2_IOC_MAGIC, 0x54, struct hwbp_v2_get_observer)

#endif /* HWBP_UAPI_H */
