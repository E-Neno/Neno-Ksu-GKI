// SPDX-License-Identifier: GPL-2.0
/* ARM64 task hardware-breakpoint capture driver for Android GKI 6.6. */

#include <linux/atomic.h>
#include <linux/build_bug.h>
#include <linux/capability.h>
#include <linux/cn_proc.h>
#include <linux/dcache.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/highmem.h>
#include <linux/hugetlb_inline.h>
#include <linux/hw_breakpoint.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/limits.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/overflow.h>
#include <linux/perf_event.h>
#include <linux/poll.h>
#include <linux/ptrace.h>
#include <linux/random.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/smp.h>
#include <linux/spinlock.h>
#include <linux/time_namespace.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>

#include <asm/hw_breakpoint.h>
#include <asm/mmu_context.h>
#include <asm/ptrace.h>

#include "hwbp_uapi.h"

#define HWBP_MAX_BREAKPOINTS  HWBP_V2_MAX_BREAKPOINTS
#define HWBP_MAX_TARGETS      HWBP_V2_MAX_TARGETS
#define HWBP_HIT_CAPACITY     HWBP_V2_HIT_CAPACITY
#define HWBP_DEVICE_NAME_LEN  6U
#define HWBP_DEVICE_NAME_PREFIX "zx"
#define HWBP_DEVICE_NAME_PREFIX_LEN 2U
#define HWBP_NAME_ATTEMPTS    32U
#define HWBP_REGISTER_ATTEMPTS 32U
#define HWBP_REAP_INTERVAL_MS 250U

enum hwbp_slot_kind {
	HWBP_SLOT_HARDWARE = 1,
	HWBP_SLOT_SOFTWARE_SAMPLE = 2,
};

/* Kept local so the versioned breakpoint UAPI remains unchanged. */
#define HWBP_OP_RENAME_PROCESS 0x808U

static const char hwbp_device_alphabet[] = "abcdefghijklmnopqrstuvwxyz";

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

static char hwbp_device_name[HWBP_DEVICE_NAME_LEN + 1];

enum hwbp_release_reason {
	HWBP_RELEASE_EXPLICIT = 0,
	HWBP_RELEASE_TARGET_CLOSE,
	HWBP_RELEASE_TARGET_EXIT,
	HWBP_RELEASE_SESSION_REVOKE,
	HWBP_RELEASE_SESSION_EXPIRE,
	HWBP_RELEASE_FILE_CLOSE,
	HWBP_RELEASE_ADD_ROLLBACK,
	HWBP_RELEASE_SESSION_RESET,
	HWBP_RELEASE_REASON_MAX,
};

struct hwbp_slot {
	struct perf_event *event;
	struct task_struct *task;
	void *hits;
	struct hwbp_file_ctx *ctx;
	/* Serializes exception-context writers with ioctl readers. */
	spinlock_t hit_lock;
	u64 next_sequence;
	u64 oldest_sequence;
	u64 dropped;
	u64 addr;
	u64 target_id;
	u32 id;
	u32 type;
	u32 len;
	u32 hit_record_size;
	u32 capture_count;
	u32 capture_data_size;
	u32 kind;
	u64 period_ns;
	u64 pc_start;
	u64 pc_end;
	struct hwbp_v2_capture_descriptor
		captures[HWBP_V2_CAPTURE_MAX_ITEMS];
	pid_t tid;
	bool used;
};

struct hwbp_target {
	struct task_struct *task;
	u64 id;
	u64 starttime;
	pid_t pid;
	bool used;
};

struct hwbp_observer {
	struct hwbp_v2_observer_record *records;
	spinlock_t lock;
	u64 next_sequence;
	u64 oldest_sequence;
	u64 dropped;
	u64 target_id;
	u64 starttime;
	u64 configured_start;
	u64 configured_end;
	u64 trigger_start;
	u64 trigger_end;
	u32 id;
	u32 flags;
	u32 stack_offset;
	u32 stack_size;
	u32 record_version;
	u32 record_size;
	pid_t pid;
	pid_t tid;
	bool used;
	bool enabled;
};

struct hwbp_file_ctx {
	/* Serializes breakpoint lifecycle and userspace hit retrieval. */
	struct mutex lock;
	struct delayed_work session_expiry_work;
	wait_queue_head_t hit_wait;
	atomic64_t hit_generation;
	atomic64_t poll_generation;
	struct hwbp_target targets[HWBP_MAX_TARGETS];
	struct hwbp_slot slots[HWBP_MAX_BREAKPOINTS];
	struct hwbp_observer observer;
	u64 session_id;
	u64 session_expires_at_boottime_ns;
	u64 next_target_id;
	u32 next_id;
	u32 next_observer_id;
	bool session_active;
	bool session_expired;
};

static atomic_t hwbp_opened = ATOMIC_INIT(0);
static atomic64_t hwbp_next_session_id = ATOMIC64_INIT(0);
static atomic64_t hwbp_release_counts[HWBP_RELEASE_REASON_MAX];
static atomic64_t hwbp_perf_events_registered = ATOMIC64_INIT(0);
static atomic64_t hwbp_perf_events_released = ATOMIC64_INIT(0);
static atomic64_t hwbp_perf_register_failures = ATOMIC64_INIT(0);
static struct hwbp_file_ctx __rcu *hwbp_observer_owner;

static bool hwbp_task_is_live(struct task_struct *task);
static u64 hwbp_task_starttime(const struct task_struct *task);
void hwbp_ptrace_observer_notify(const struct pt_regs *regs,
				 u64 configured_addr, u64 trigger_addr,
				 u32 type, u32 len);

static_assert(sizeof(struct hwbp_registers) == 288);
static_assert(sizeof(struct hwbp_hit) == 352);
static_assert(sizeof(struct hwbp_v2_capture_descriptor) == 32);
static_assert(sizeof(struct hwbp_v2_capture_result) == 24);
static_assert(sizeof(struct hwbp_hit_capture) == 1072);
static_assert(sizeof(struct hwbp_config) == 32);
static_assert(sizeof(struct hwbp_control) == 16);
static_assert(sizeof(struct hwbp_get_hits) == 64);
static_assert(sizeof(struct hwbp_v2_query) == 80);
static_assert(sizeof(struct hwbp_v2_session) == 48);
static_assert(sizeof(struct hwbp_v2_target) == 64);
static_assert(sizeof(struct hwbp_v2_process_record) == 32);
static_assert(sizeof(struct hwbp_v2_process_query) == 64);
static_assert(sizeof(struct hwbp_v2_map_record) == 96);
static_assert(sizeof(struct hwbp_v2_map_query) == 72);
static_assert(sizeof(struct hwbp_v2_bp_config) == 56);
static_assert(sizeof(struct hwbp_v2_bp_capture_config) == 88);
static_assert(sizeof(struct hwbp_v2_bp_control) == 40);
static_assert(sizeof(struct hwbp_v2_get_hits) == 88);
static_assert(sizeof(struct hwbp_v2_get_capture_hits) == 96);
static_assert(sizeof(struct hwbp_v2_sample_record) == 328);
static_assert(sizeof(struct hwbp_v2_sample_config) == 80);
static_assert(sizeof(struct hwbp_v2_sample_control) == 40);
static_assert(sizeof(struct hwbp_v2_get_samples) == 96);
static_assert(sizeof(struct hwbp_v2_observer_record) == 416);
static_assert(sizeof(struct hwbp_v2_observer_config) == 96);
static_assert(sizeof(struct hwbp_v2_observer_control) == 40);
static_assert(sizeof(struct hwbp_v2_get_observer) == 96);
static_assert(sizeof(struct hwbp_v2_mem_item) == 16);
static_assert(sizeof(struct hwbp_v2_mem_batch) == 72);

static bool hwbp_device_name_reserved(const char *name)
{
	size_t index;

	for (index = 0; index < ARRAY_SIZE(hwbp_reserved_device_names);
	     index++) {
		if (!strcmp(name, hwbp_reserved_device_names[index]))
			return true;
	}
	return false;
}

static int hwbp_generate_device_name(void)
{
	u32 attempt;

	for (attempt = 0; attempt < HWBP_NAME_ATTEMPTS; attempt++) {
		u32 index;

		memcpy(hwbp_device_name, HWBP_DEVICE_NAME_PREFIX,
		       HWBP_DEVICE_NAME_PREFIX_LEN);
		for (index = HWBP_DEVICE_NAME_PREFIX_LEN;
		     index < HWBP_DEVICE_NAME_LEN; index++) {
			u32 random_index;

			random_index = get_random_u32_below(sizeof(hwbp_device_alphabet) - 1);
			hwbp_device_name[index] =
				hwbp_device_alphabet[random_index];
		}
		hwbp_device_name[HWBP_DEVICE_NAME_LEN] = '\0';
		if (!hwbp_device_name_reserved(hwbp_device_name))
			return 0;
	}
	return -EAGAIN;
}

static void *hwbp_slot_hit(struct hwbp_slot *slot, u32 index)
{
	return (u8 *)slot->hits + (size_t)index * slot->hit_record_size;
}

static const void __user *hwbp_capture_user_ptr(u64 address)
{
	return untagged_addr(u64_to_user_ptr(address));
}

static int hwbp_capture_resolve_address(
	const struct hwbp_v2_capture_descriptor *descriptor,
	const struct pt_regs *regs, u64 *address)
{
	u64 base;
	u64 delta;
	u64 end;

	if (descriptor->mode == HWBP_V2_CAPTURE_ABSOLUTE) {
		*address = descriptor->address;
	} else {
		if (descriptor->reg < 31)
			base = regs->regs[descriptor->reg];
		else if (descriptor->reg == HWBP_V2_CAPTURE_REG_SP)
			base = regs->sp;
		else if (descriptor->reg == HWBP_V2_CAPTURE_REG_PC)
			base = regs->pc;
		else
			return -EINVAL;
		if (descriptor->offset >= 0) {
			if (check_add_overflow(base, (u64)descriptor->offset,
					       address))
				return -EOVERFLOW;
		} else {
			delta = (u64)(-(descriptor->offset + 1)) + 1;
			if (check_sub_overflow(base, delta, address))
				return -EOVERFLOW;
		}
	}
	if (!*address || check_add_overflow(*address, (u64)descriptor->size,
					    &end))
		return -EFAULT;
	if (!access_ok(hwbp_capture_user_ptr(*address), descriptor->size))
		return -EFAULT;
	return 0;
}

static void hwbp_capture_memory(struct hwbp_slot *slot,
				struct hwbp_hit_capture *capture,
				const struct pt_regs *regs)
{
	u32 offset = 0;
	u32 index;

	capture->capture_version = HWBP_V2_CAPTURE_VERSION;
	capture->capture_count = (u16)slot->capture_count;
	capture->capture_data_size = slot->capture_data_size;
	for (index = 0; index < slot->capture_count; index++) {
		const struct hwbp_v2_capture_descriptor *descriptor =
			&slot->captures[index];
		struct hwbp_v2_capture_result *result =
			&capture->captures[index];
		u64 address = 0;
		int ret;

		result->requested_size = descriptor->size;
		result->data_offset = offset;
		ret = hwbp_capture_resolve_address(descriptor, regs, &address);
		result->address = address;
		if (!ret && copy_from_user_nofault(capture->capture_data + offset,
						  hwbp_capture_user_ptr(address),
						  descriptor->size))
			ret = -EFAULT;
		if (ret) {
			memzero_explicit(capture->capture_data + offset,
					 descriptor->size);
			result->status = ret;
			result->data_size = 0;
		} else {
			result->status = (s32)descriptor->size;
			result->data_size = descriptor->size;
		}
		offset += descriptor->size;
	}
}

static void hwbp_capture_hit(struct perf_event *event,
			     struct perf_sample_data *data,
			     struct pt_regs *regs)
{
	struct hwbp_slot *slot = event->overflow_handler_context;
	struct hwbp_hit *hit;
	void *record;
	unsigned long irq_flags;
	u64 trigger_addr;
	u64 sequence;
	u32 index;

	(void)data;
	if (!slot || !slot->hits || !regs || !user_mode(regs))
		return;

	/*
	 * ARM64 only performs its automatic single-step dance for the default
	 * perf overflow handler. A custom capture callback must disarm the event
	 * before returning or the same instruction can trap repeatedly.
	 */
	perf_event_disable_local(event);

	trigger_addr = counter_arch_bp(event)->trigger;
	if (!trigger_addr)
		trigger_addr = event->attr.bp_addr;

	spin_lock_irqsave(&slot->hit_lock, irq_flags);
	sequence = ++slot->next_sequence;
	if (!slot->oldest_sequence)
		slot->oldest_sequence = sequence;
	if (sequence - slot->oldest_sequence >= HWBP_HIT_CAPACITY) {
		slot->oldest_sequence++;
		slot->dropped++;
	}

	index = (u32)((sequence - 1) % HWBP_HIT_CAPACITY);
	record = hwbp_slot_hit(slot, index);
	memset(record, 0, slot->hit_record_size);
	hit = record;
	hit->version = slot->capture_count ? HWBP_V2_CAPTURE_HIT_VERSION :
					      HWBP_ABI_VERSION;
	hit->breakpoint_id = slot->id;
	hit->sequence = sequence;
	hit->timestamp_ns = ktime_get_mono_fast_ns();
	hit->configured_addr = slot->addr;
	hit->trigger_addr = trigger_addr;
	hit->tgid = task_tgid_nr(current);
	hit->tid = task_pid_nr(current);
	hit->cpu = raw_smp_processor_id();
	hit->type = slot->type;
	hit->len = slot->len;
	hit->flags = HWBP_HIT_F_USER_MODE | HWBP_HIT_F_AUTO_DISABLED;
	memcpy(hit->registers.regs, regs->regs,
	       sizeof(hit->registers.regs));
	hit->registers.sp = regs->sp;
	hit->registers.pc = regs->pc;
	hit->registers.pstate = regs->pstate;
	hit->registers.orig_x0 = regs->orig_x0;
	hit->registers.syscallno = regs->syscallno;
	if (slot->capture_count)
		hwbp_capture_memory(slot, record, regs);
	spin_unlock_irqrestore(&slot->hit_lock, irq_flags);
	atomic64_inc(&slot->ctx->hit_generation);
	wake_up_interruptible_poll(&slot->ctx->hit_wait,
				   EPOLLIN | EPOLLRDNORM);
}

static void hwbp_sample_hit(struct perf_event *event,
			    struct perf_sample_data *data,
			    struct pt_regs *regs)
{
	struct hwbp_slot *slot = event->overflow_handler_context;
	struct hwbp_v2_sample_record *sample;
	unsigned long irq_flags;
	u64 sequence;
	u32 index;

	(void)data;
	if (!slot || slot->kind != HWBP_SLOT_SOFTWARE_SAMPLE ||
	    !slot->hits || !regs || !user_mode(regs))
		return;
	if ((slot->pc_start || slot->pc_end) &&
	    (regs->pc < slot->pc_start || regs->pc >= slot->pc_end))
		return;

	spin_lock_irqsave(&slot->hit_lock, irq_flags);
	sequence = ++slot->next_sequence;
	if (!slot->oldest_sequence)
		slot->oldest_sequence = sequence;
	if (sequence - slot->oldest_sequence >= HWBP_HIT_CAPACITY) {
		slot->oldest_sequence++;
		slot->dropped++;
	}
	index = (u32)((sequence - 1) % HWBP_HIT_CAPACITY);
	sample = hwbp_slot_hit(slot, index);
	memset(sample, 0, slot->hit_record_size);
	sample->version = HWBP_V2_SAMPLE_RECORD_VERSION;
	sample->sampler_id = slot->id;
	sample->sequence = sequence;
	sample->timestamp_ns = ktime_get_mono_fast_ns();
	sample->tgid = task_tgid_nr(current);
	sample->tid = task_pid_nr(current);
	sample->cpu = raw_smp_processor_id();
	sample->flags = HWBP_V2_SAMPLE_F_USER_MODE;
	if (slot->pc_start || slot->pc_end)
		sample->flags |= HWBP_V2_SAMPLE_F_PC_FILTER_MATCH;
	memcpy(sample->registers.regs, regs->regs,
	       sizeof(sample->registers.regs));
	sample->registers.sp = regs->sp;
	sample->registers.pc = regs->pc;
	sample->registers.pstate = regs->pstate;
	sample->registers.orig_x0 = regs->orig_x0;
	sample->registers.syscallno = regs->syscallno;
	spin_unlock_irqrestore(&slot->hit_lock, irq_flags);
	atomic64_inc(&slot->ctx->hit_generation);
	wake_up_interruptible_poll(&slot->ctx->hit_wait,
				   EPOLLIN | EPOLLRDNORM);
}

void hwbp_ptrace_observer_notify(const struct pt_regs *regs,
				 u64 configured_addr, u64 trigger_addr,
				 u32 type, u32 len)
{
	struct hwbp_v2_observer_record *record;
	struct hwbp_file_ctx *ctx;
	struct hwbp_observer *observer;
	unsigned long irq_flags;
	u64 starttime;
	u64 sequence;
	u32 index;
	bool captured = false;

	if (!regs || !user_mode(regs))
		return;
	rcu_read_lock();
	ctx = rcu_dereference(hwbp_observer_owner);
	if (!ctx)
		goto out_rcu;
	observer = &ctx->observer;
	if (!READ_ONCE(observer->enabled) ||
	    task_tgid_nr(current) != READ_ONCE(observer->pid) ||
	    (READ_ONCE(observer->tid) &&
	     task_pid_nr(current) != READ_ONCE(observer->tid)))
		goto out_rcu;
	starttime = hwbp_task_starttime(current->group_leader);
	if (!starttime || starttime != READ_ONCE(observer->starttime))
		goto out_rcu;
	if ((READ_ONCE(observer->flags) &
	     HWBP_V2_OBSERVER_CONFIG_F_CONFIGURED_RANGE) &&
	    (configured_addr < READ_ONCE(observer->configured_start) ||
	     configured_addr >= READ_ONCE(observer->configured_end)))
		goto out_rcu;
	if ((READ_ONCE(observer->flags) &
	     HWBP_V2_OBSERVER_CONFIG_F_TRIGGER_RANGE) &&
	    (trigger_addr < READ_ONCE(observer->trigger_start) ||
	     trigger_addr >= READ_ONCE(observer->trigger_end)))
		goto out_rcu;

	spin_lock_irqsave(&observer->lock, irq_flags);
	if (!observer->enabled || !observer->records)
		goto out_unlock;
	sequence = ++observer->next_sequence;
	if (!observer->oldest_sequence)
		observer->oldest_sequence = sequence;
	if (sequence - observer->oldest_sequence >=
	    HWBP_V2_OBSERVER_CAPACITY) {
		observer->oldest_sequence++;
		observer->dropped++;
	}
	index = (u32)((sequence - 1) % HWBP_V2_OBSERVER_CAPACITY);
	record = &observer->records[index];
	memset(record, 0, sizeof(*record));
	record->version = observer->record_version;
	record->flags = HWBP_V2_OBSERVER_F_USER_MODE;
	record->sequence = sequence;
	record->timestamp_ns = ktime_get_mono_fast_ns();
	record->configured_addr = configured_addr;
	record->trigger_addr = trigger_addr;
	record->tgid = task_tgid_nr(current);
	record->tid = task_pid_nr(current);
	record->cpu = raw_smp_processor_id();
	record->type = type;
	record->len = len;
	record->starttime = starttime;
	record->x2_address = regs->regs[2];
	record->x2_size = HWBP_V2_OBSERVER_X2_SIZE;
	memcpy(record->registers.regs, regs->regs,
	       sizeof(record->registers.regs));
	record->registers.sp = regs->sp;
	record->registers.pc = regs->pc;
	record->registers.pstate = regs->pstate;
	record->registers.orig_x0 = regs->orig_x0;
	record->registers.syscallno = regs->syscallno;
	if (!record->x2_address ||
	    !access_ok(hwbp_capture_user_ptr(record->x2_address),
		       HWBP_V2_OBSERVER_X2_SIZE) ||
	    copy_from_user_nofault(
		record->x2_data,
		hwbp_capture_user_ptr(record->x2_address),
		HWBP_V2_OBSERVER_X2_SIZE)) {
		record->x2_status = -EFAULT;
		memzero_explicit(record->x2_data,
				 HWBP_V2_OBSERVER_X2_SIZE);
	} else {
		record->x2_status = HWBP_V2_OBSERVER_X2_SIZE;
		record->flags |= HWBP_V2_OBSERVER_F_X2_CAPTURED;
	}
	if (observer->stack_size) {
		u64 sp_source = regs->sp + observer->stack_offset;

		if (sp_source < regs->sp ||
		    !access_ok(hwbp_capture_user_ptr(sp_source),
			  observer->stack_size) ||
		    copy_from_user_nofault(
			record->sp_data, hwbp_capture_user_ptr(sp_source),
			observer->stack_size)) {
			record->sp_status = -EFAULT;
			memzero_explicit(record->sp_data,
					 HWBP_V2_OBSERVER_STACK_DATA_MAX);
		} else {
			record->sp_status = observer->stack_size;
			record->sp_size = observer->stack_size;
			record->flags |= HWBP_V2_OBSERVER_F_SP_CAPTURED;
		}
	}
	captured = true;
out_unlock:
	spin_unlock_irqrestore(&observer->lock, irq_flags);
	if (captured) {
		atomic64_inc(&ctx->hit_generation);
		wake_up_interruptible_poll(&ctx->hit_wait,
					   EPOLLIN | EPOLLRDNORM);
	}
out_rcu:
	rcu_read_unlock();
}
EXPORT_SYMBOL_GPL(hwbp_ptrace_observer_notify);

static bool hwbp_type_valid(u32 type)
{
	return type == HWBP_TYPE_R || type == HWBP_TYPE_W ||
	       type == HWBP_TYPE_RW || type == HWBP_TYPE_X;
}

static int hwbp_validate_breakpoint(pid_t tid, u32 type, u64 addr, u32 len)
{
	u64 end;

	if (tid <= 0 || !addr || !hwbp_type_valid(type))
		return -EINVAL;
	if (len != HW_BREAKPOINT_LEN_1 && len != HW_BREAKPOINT_LEN_2 &&
	    len != HW_BREAKPOINT_LEN_4 && len != HW_BREAKPOINT_LEN_8)
		return -EINVAL;
	if (type == HWBP_TYPE_X) {
		if (len != HW_BREAKPOINT_LEN_4 ||
		    (addr & (HW_BREAKPOINT_LEN_4 - 1)))
			return -EINVAL;
	} else if ((addr & (HW_BREAKPOINT_LEN_8 - 1)) + len >
		   HW_BREAKPOINT_LEN_8) {
		return -EINVAL;
	}
	if (check_add_overflow(addr, (u64)len, &end))
		return -EOVERFLOW;

	return 0;
}

static int hwbp_validate_capture_descriptors(
	const struct hwbp_v2_capture_descriptor *descriptors, u32 count,
	u32 expected_data_size)
{
	u32 data_size = 0;
	u32 index;

	if (!count || count > HWBP_V2_CAPTURE_MAX_ITEMS)
		return -EINVAL;
	for (index = 0; index < count; index++) {
		const struct hwbp_v2_capture_descriptor *descriptor =
			&descriptors[index];
		u64 end;
		u32 next_size;

		if (!descriptor->size ||
		    descriptor->size > HWBP_V2_CAPTURE_ITEM_MAX ||
		    descriptor->reserved)
			return -EINVAL;
		switch (descriptor->mode) {
		case HWBP_V2_CAPTURE_ABSOLUTE:
			if (!descriptor->address || descriptor->reg ||
			    descriptor->offset ||
			    check_add_overflow(descriptor->address,
					       (u64)descriptor->size, &end))
				return -EINVAL;
			break;
		case HWBP_V2_CAPTURE_REGISTER:
			if (descriptor->address ||
			    descriptor->reg > HWBP_V2_CAPTURE_REG_PC)
				return -EINVAL;
			break;
		default:
			return -EINVAL;
		}
		if (check_add_overflow(data_size, descriptor->size, &next_size) ||
		    next_size > HWBP_V2_CAPTURE_DATA_MAX)
			return -EMSGSIZE;
		data_size = next_size;
	}
	return data_size == expected_data_size ? 0 : -EINVAL;
}

static struct hwbp_slot *hwbp_find_slot(struct hwbp_file_ctx *ctx, u32 id)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++) {
		if (ctx->slots[i].used && ctx->slots[i].id == id)
			return &ctx->slots[i];
	}
	return NULL;
}

static struct hwbp_slot *hwbp_find_free_slot(struct hwbp_file_ctx *ctx)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++) {
		if (!ctx->slots[i].used)
			return &ctx->slots[i];
	}
	return NULL;
}

static u32 hwbp_allocate_id(struct hwbp_file_ctx *ctx)
{
	u32 attempts;

	for (attempts = 0; attempts < U32_MAX; attempts++) {
		u32 id = ++ctx->next_id;

		if (!id)
			continue;
		if (!hwbp_find_slot(ctx, id))
			return id;
	}
	return 0;
}

static struct hwbp_target *hwbp_find_target(struct hwbp_file_ctx *ctx,
					     u64 id)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_TARGETS; i++) {
		if (ctx->targets[i].used && ctx->targets[i].id == id)
			return &ctx->targets[i];
	}
	return NULL;
}

static struct hwbp_target *hwbp_find_free_target(struct hwbp_file_ctx *ctx)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_TARGETS; i++) {
		if (!ctx->targets[i].used)
			return &ctx->targets[i];
	}
	return NULL;
}

static u64 hwbp_allocate_target_id(struct hwbp_file_ctx *ctx)
{
	u32 attempts;

	for (attempts = 0; attempts < U32_MAX; attempts++) {
		u64 id = ++ctx->next_target_id;

		if (!id)
			continue;
		if (!hwbp_find_target(ctx, id))
			return id;
	}
	return 0;
}

static void hwbp_destroy_slot(struct hwbp_slot *slot,
			      enum hwbp_release_reason reason)
{
	struct perf_event *event;

	if (!slot->used)
		return;
	event = xchg(&slot->event, NULL);
	if (event) {
		perf_event_disable(event);
		if (slot->kind == HWBP_SLOT_SOFTWARE_SAMPLE)
			perf_event_release_kernel(event);
		else
			unregister_hw_breakpoint(event);
		atomic64_inc(&hwbp_perf_events_released);
		if (reason < HWBP_RELEASE_REASON_MAX)
			atomic64_inc(&hwbp_release_counts[reason]);
	}
	if (slot->task)
		put_task_struct(slot->task);
	if (slot->hits && slot->hit_record_size)
		memzero_explicit(slot->hits,
				 (size_t)HWBP_HIT_CAPACITY * slot->hit_record_size);
	kvfree(slot->hits);
	memset(slot, 0, sizeof(*slot));
}

static void hwbp_destroy_target(struct hwbp_target *target)
{
	if (!target->used)
		return;
	if (target->task)
		put_task_struct(target->task);
	memset(target, 0, sizeof(*target));
}

static void hwbp_clear_locked(struct hwbp_file_ctx *ctx,
			      enum hwbp_release_reason reason)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++)
		hwbp_destroy_slot(&ctx->slots[i], reason);
}

static void hwbp_clear_kind_locked(struct hwbp_file_ctx *ctx, u32 kind,
				   enum hwbp_release_reason reason)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++)
		if (ctx->slots[i].used && ctx->slots[i].kind == kind)
			hwbp_destroy_slot(&ctx->slots[i], reason);
}

static void hwbp_observer_clear_locked(struct hwbp_file_ctx *ctx)
{
	struct hwbp_v2_observer_record *records;

	if (!ctx->observer.used)
		return;
	WRITE_ONCE(ctx->observer.enabled, false);
	if (rcu_access_pointer(hwbp_observer_owner) == ctx)
		RCU_INIT_POINTER(hwbp_observer_owner, NULL);
	synchronize_rcu();
	records = xchg(&ctx->observer.records, NULL);
	if (records) {
		memzero_explicit(records,
			(size_t)HWBP_V2_OBSERVER_CAPACITY * sizeof(*records));
		kvfree(records);
	}
	memset(&ctx->observer, 0, sizeof(ctx->observer));
}

static void hwbp_clear_target_breakpoints_locked(struct hwbp_file_ctx *ctx,
						  u64 target_id,
						  enum hwbp_release_reason reason)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++) {
		if (ctx->slots[i].used && ctx->slots[i].target_id == target_id)
			hwbp_destroy_slot(&ctx->slots[i], reason);
	}
	if (ctx->observer.used && ctx->observer.target_id == target_id)
		hwbp_observer_clear_locked(ctx);
}

static void hwbp_clear_targets_locked(struct hwbp_file_ctx *ctx)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_TARGETS; i++)
		hwbp_destroy_target(&ctx->targets[i]);
}

static bool hwbp_has_lifecycle_state_locked(struct hwbp_file_ctx *ctx)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++) {
		if (ctx->slots[i].used)
			return true;
	}
	for (i = 0; i < HWBP_MAX_TARGETS; i++) {
		if (ctx->targets[i].used)
			return true;
	}
	if (ctx->observer.used)
		return true;
	return false;
}

static void hwbp_reap_dead_owners_locked(struct hwbp_file_ctx *ctx)
{
	u32 i;

	for (i = 0; i < HWBP_MAX_BREAKPOINTS; i++) {
		struct hwbp_slot *slot = &ctx->slots[i];

		if (slot->used && slot->task && !hwbp_task_is_live(slot->task))
			hwbp_destroy_slot(slot, HWBP_RELEASE_TARGET_EXIT);
	}
	for (i = 0; i < HWBP_MAX_TARGETS; i++) {
		struct hwbp_target *target = &ctx->targets[i];

		if (!target->used || !target->task ||
		    hwbp_task_is_live(target->task))
			continue;
		hwbp_clear_target_breakpoints_locked(ctx, target->id,
						     HWBP_RELEASE_TARGET_EXIT);
		hwbp_destroy_target(target);
	}
}

static void hwbp_session_clear_locked(struct hwbp_file_ctx *ctx,
				      bool expired,
				      enum hwbp_release_reason reason)
{
	ctx->session_id = 0;
	ctx->session_expires_at_boottime_ns = 0;
	ctx->session_active = false;
	ctx->session_expired = expired;
	hwbp_clear_locked(ctx, reason);
	hwbp_observer_clear_locked(ctx);
	hwbp_clear_targets_locked(ctx);
	atomic64_inc(&ctx->hit_generation);
	wake_up_interruptible_poll(&ctx->hit_wait, EPOLLERR);
}

static void hwbp_session_expire_locked(struct hwbp_file_ctx *ctx, u64 now)
{
	if (ctx->session_active &&
	    now >= ctx->session_expires_at_boottime_ns)
		hwbp_session_clear_locked(ctx, true,
					  HWBP_RELEASE_SESSION_EXPIRE);
}

static int hwbp_session_check_locked(struct hwbp_file_ctx *ctx,
				     u64 session_id)
{
	hwbp_session_expire_locked(ctx, ktime_get_boottime_ns());
	if (!ctx->session_active)
		return ctx->session_expired ? -EKEYEXPIRED : -EACCES;
	if (!session_id)
		return -EINVAL;
	if (session_id != ctx->session_id)
		return -ESTALE;
	return 0;
}

static int hwbp_session_check(struct hwbp_file_ctx *ctx, u64 session_id)
{
	int ret;

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, session_id);
	mutex_unlock(&ctx->lock);
	return ret;
}

static u64 hwbp_new_session_id(void)
{
	u64 id;

	id = (u64)atomic64_inc_return(&hwbp_next_session_id);
	if (!id)
		id = (u64)atomic64_inc_return(&hwbp_next_session_id);
	return id;
}

static unsigned long hwbp_session_delay_jiffies(u64 expires_at, u64 now)
{
	u64 remaining;
	unsigned long delay;

	if (expires_at <= now)
		return 1;
	remaining = expires_at - now;
	delay = nsecs_to_jiffies(remaining);
	return delay ? delay : 1;
}

static void hwbp_session_expiry_work(struct work_struct *work)
{
	struct hwbp_file_ctx *ctx;
	unsigned long delay = 0;
	u64 now;

	ctx = container_of(to_delayed_work(work), struct hwbp_file_ctx,
			   session_expiry_work);
	mutex_lock(&ctx->lock);
	now = ktime_get_boottime_ns();
	hwbp_session_expire_locked(ctx, now);
	hwbp_reap_dead_owners_locked(ctx);
	if (ctx->session_active)
		delay = hwbp_session_delay_jiffies(
			ctx->session_expires_at_boottime_ns, now);
	if (hwbp_has_lifecycle_state_locked(ctx)) {
		unsigned long reap_delay =
			msecs_to_jiffies(HWBP_REAP_INTERVAL_MS);

		if (!delay || reap_delay < delay)
			delay = reap_delay;
	}
	mutex_unlock(&ctx->lock);

	if (delay)
		schedule_delayed_work(&ctx->session_expiry_work, delay);
}

static int hwbp_session_request_from_user(struct hwbp_v2_session *request,
					  void __user *argp)
{
	if (copy_from_user(request, argp, sizeof(*request)))
		return -EFAULT;
	if (request->version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (request->expires_at_boottime_ns || request->flags ||
	    request->reserved[0] || request->reserved[1])
		return -EINVAL;
	return 0;
}

static int hwbp_normalize_lease(u32 *lease_ms)
{
	if (!*lease_ms)
		*lease_ms = HWBP_V2_SESSION_DEFAULT_LEASE_MS;
	if (*lease_ms < HWBP_V2_SESSION_MIN_LEASE_MS ||
	    *lease_ms > HWBP_V2_SESSION_MAX_LEASE_MS)
		return -ERANGE;
	return 0;
}

static long hwbp_v2_session_begin(struct hwbp_file_ctx *ctx,
				  void __user *argp)
{
	struct hwbp_v2_session request;
	u64 now;
	int ret;

	ret = hwbp_session_request_from_user(&request, argp);
	if (ret)
		return ret;
	if (request.session_id)
		return -EINVAL;
	ret = hwbp_normalize_lease(&request.lease_ms);
	if (ret)
		return ret;

	mutex_lock(&ctx->lock);
	now = ktime_get_boottime_ns();
	hwbp_session_expire_locked(ctx, now);
	if (ctx->session_active) {
		ret = -EALREADY;
		goto out_unlock;
	}

	/* A new broker session always starts from an empty breakpoint set. */
	hwbp_clear_locked(ctx, HWBP_RELEASE_SESSION_RESET);
	ctx->session_id = hwbp_new_session_id();
	ctx->session_expires_at_boottime_ns =
		now + (u64)request.lease_ms * NSEC_PER_MSEC;
	ctx->session_active = true;
	ctx->session_expired = false;
	request.session_id = ctx->session_id;
	request.expires_at_boottime_ns =
		ctx->session_expires_at_boottime_ns;
	if (copy_to_user(argp, &request, sizeof(request))) {
		hwbp_session_clear_locked(ctx, false,
					  HWBP_RELEASE_SESSION_RESET);
		ret = -EFAULT;
	} else {
		ret = 0;
	}

out_unlock:
	mutex_unlock(&ctx->lock);
	if (!ret)
		mod_delayed_work(system_wq, &ctx->session_expiry_work,
				 msecs_to_jiffies(request.lease_ms));
	return ret;
}

static long hwbp_v2_session_renew(struct hwbp_file_ctx *ctx,
				  void __user *argp)
{
	struct hwbp_v2_session request;
	u64 previous_expiry;
	u64 now;
	int ret;

	ret = hwbp_session_request_from_user(&request, argp);
	if (ret)
		return ret;
	if (!request.session_id)
		return -EINVAL;
	ret = hwbp_normalize_lease(&request.lease_ms);
	if (ret)
		return ret;

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, request.session_id);
	if (ret)
		goto out_unlock;
	now = ktime_get_boottime_ns();
	previous_expiry = ctx->session_expires_at_boottime_ns;
	ctx->session_expires_at_boottime_ns =
		now + (u64)request.lease_ms * NSEC_PER_MSEC;
	request.expires_at_boottime_ns =
		ctx->session_expires_at_boottime_ns;
	if (copy_to_user(argp, &request, sizeof(request))) {
		ctx->session_expires_at_boottime_ns = previous_expiry;
		ret = -EFAULT;
	} else {
		ret = 0;
	}

out_unlock:
	mutex_unlock(&ctx->lock);
	if (!ret)
		mod_delayed_work(system_wq, &ctx->session_expiry_work,
				 msecs_to_jiffies(request.lease_ms));
	return ret;
}

static long hwbp_v2_session_revoke(struct hwbp_file_ctx *ctx,
				   void __user *argp)
{
	struct hwbp_v2_session request;
	int ret;

	ret = hwbp_session_request_from_user(&request, argp);
	if (ret)
		return ret;
	if (!request.session_id || request.lease_ms)
		return -EINVAL;

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, request.session_id);
	if (!ret)
		hwbp_session_clear_locked(ctx, false,
					  HWBP_RELEASE_SESSION_REVOKE);
	mutex_unlock(&ctx->lock);
	return ret;
}

static bool hwbp_task_is_live(struct task_struct *task)
{
	struct mm_struct *mm;

	if (!pid_alive(task) ||
	    (READ_ONCE(task->flags) & PF_EXITING) ||
	    READ_ONCE(task->exit_state))
		return false;
	mm = get_task_mm(task);
	if (!mm)
		return false;
	mmput(mm);
	return true;
}

static int hwbp_get_target_task(pid_t tid, struct task_struct **out_task)
{
	struct task_struct *task;

	task = find_get_task_by_vpid(tid);
	if (!task)
		return -ESRCH;
	if (!hwbp_task_is_live(task)) {
		put_task_struct(task);
		return -ESRCH;
	}
	if (!ptrace_may_access(task, PTRACE_MODE_ATTACH_REALCREDS)) {
		put_task_struct(task);
		return -EACCES;
	}
	*out_task = task;
	return 0;
}

static u64 hwbp_task_starttime(const struct task_struct *task)
{
	return nsec_to_clock_t(
		timens_add_boottime_ns(READ_ONCE(task->start_boottime)));
}

static int hwbp_target_validate_locked(struct hwbp_target *target,
					pid_t pid, u64 expected_starttime)
{
	u64 starttime;

	if (!target || !target->used || !target->task)
		return -ENOENT;
	if (pid != target->pid ||
	    (expected_starttime && expected_starttime != target->starttime))
		return -ESTALE;
	if (!hwbp_task_is_live(target->task) ||
	    !thread_group_leader(target->task))
		return -ESTALE;
	starttime = hwbp_task_starttime(target->task);
	if (!starttime || starttime != target->starttime)
		return -ESTALE;
	if (!ptrace_may_access(target->task, PTRACE_MODE_ATTACH_REALCREDS))
		return -EACCES;
	return 0;
}

static int hwbp_target_check(struct hwbp_file_ctx *ctx, u64 session_id,
			     u64 target_id, pid_t pid)
{
	struct hwbp_target *target;
	int ret;

	if (!target_id)
		return 0;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, session_id);
	if (ret)
		goto out_unlock;
	target = hwbp_find_target(ctx, target_id);
	ret = hwbp_target_validate_locked(target, pid, 0);
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static int hwbp_target_request_from_user(struct hwbp_v2_target *request,
					 void __user *argp, bool open)
{
	if (copy_from_user(request, argp, sizeof(*request)))
		return -EFAULT;
	if (request->version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (request->pid <= 0 || !request->session_id || request->starttime ||
	    request->flags || request->reserved0 || request->reserved[0] ||
	    request->reserved[1] || (open ? request->target_id != 0 :
				       request->target_id == 0))
		return -EINVAL;
	return 0;
}

static long hwbp_v2_target_open(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_v2_target request;
	struct hwbp_target *target;
	struct task_struct *task = NULL;
	u64 starttime;
	u64 id;
	u32 i;
	long ret;

	ret = hwbp_target_request_from_user(&request, argp, true);
	if (ret)
		return ret;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		return ret;
	ret = hwbp_get_target_task(request.pid, &task);
	if (ret)
		return ret;
	if (!thread_group_leader(task)) {
		ret = -EINVAL;
		goto out_task;
	}
	starttime = hwbp_task_starttime(task);
	if (!starttime) {
		ret = -EIO;
		goto out_task;
	}
	if (request.expected_starttime &&
	    request.expected_starttime != starttime) {
		ret = -ESTALE;
		goto out_task;
	}

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, request.session_id);
	if (ret)
		goto out_unlock;
	if (!hwbp_task_is_live(task)) {
		ret = -ESRCH;
		goto out_unlock;
	}
	if (!ptrace_may_access(task, PTRACE_MODE_ATTACH_REALCREDS)) {
		ret = -EACCES;
		goto out_unlock;
	}
	for (i = 0; i < HWBP_MAX_TARGETS; i++) {
		if (ctx->targets[i].used && ctx->targets[i].pid == request.pid &&
		    ctx->targets[i].starttime == starttime) {
			ret = -EEXIST;
			goto out_unlock;
		}
	}
	target = hwbp_find_free_target(ctx);
	if (!target) {
		ret = -ENOSPC;
		goto out_unlock;
	}
	id = hwbp_allocate_target_id(ctx);
	if (!id) {
		ret = -ENOSPC;
		goto out_unlock;
	}
	target->task = task;
	target->id = id;
	target->starttime = starttime;
	target->pid = request.pid;
	target->used = true;
	task = NULL;
	request.target_id = id;
	request.starttime = starttime;
	if (copy_to_user(argp, &request, sizeof(request))) {
		hwbp_destroy_target(target);
		ret = -EFAULT;
	} else {
		ret = 0;
	}

out_unlock:
	mutex_unlock(&ctx->lock);
out_task:
	if (task)
		put_task_struct(task);
	return ret;
}

static long hwbp_v2_target_validate(struct hwbp_file_ctx *ctx,
					void __user *argp)
{
	struct hwbp_v2_target request;
	struct hwbp_target *target;
	long ret;

	ret = hwbp_target_request_from_user(&request, argp, false);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, request.session_id);
	if (ret)
		goto out_unlock;
	target = hwbp_find_target(ctx, request.target_id);
	ret = hwbp_target_validate_locked(target, request.pid,
					  request.expected_starttime);
	if (ret)
		goto out_unlock;
	request.starttime = target->starttime;
	if (copy_to_user(argp, &request, sizeof(request)))
		ret = -EFAULT;
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static long hwbp_v2_target_close(struct hwbp_file_ctx *ctx,
				     void __user *argp)
{
	struct hwbp_v2_target request;
	struct hwbp_target *target;
	long ret;

	ret = hwbp_target_request_from_user(&request, argp, false);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, request.session_id);
	if (ret)
		goto out_unlock;
	target = hwbp_find_target(ctx, request.target_id);
	if (!target) {
		ret = -ENOENT;
		goto out_unlock;
	}
	if (target->pid != request.pid ||
	    (request.expected_starttime &&
	     request.expected_starttime != target->starttime)) {
		ret = -ESTALE;
		goto out_unlock;
	}
	hwbp_clear_target_breakpoints_locked(ctx, target->id,
					     HWBP_RELEASE_TARGET_CLOSE);
	hwbp_destroy_target(target);
	ret = 0;
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static bool hwbp_process_name_valid(const char name[HWBP_V2_PROCESS_NAME_MAX])
{
	size_t length;
	size_t index;

	length = strnlen(name, HWBP_V2_PROCESS_NAME_MAX);
	if (!length || length == HWBP_V2_PROCESS_NAME_MAX)
		return false;
	for (index = length + 1; index < HWBP_V2_PROCESS_NAME_MAX; index++) {
		if (name[index])
			return false;
	}
	return true;
}

static long hwbp_v2_process_find(struct hwbp_file_ctx *ctx,
				 void __user *argp)
{
	struct hwbp_v2_process_query request;
	struct hwbp_v2_process_record *records = NULL;
	struct task_struct *tasks[HWBP_V2_PROCESS_DISCOVER_MAX] = { };
	struct task_struct *task;
	u32 candidate_count = 0;
	u32 count = 0;
	u32 index;
	long ret;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.session_id || !request.records_ptr || !request.capacity ||
	    request.capacity > HWBP_V2_PROCESS_DISCOVER_MAX || request.count ||
	    request.flags || request.reserved[0] || request.reserved[1] ||
	    !hwbp_process_name_valid(request.comm))
		return -EINVAL;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		return ret;
	records = kcalloc(request.capacity, sizeof(*records), GFP_KERNEL);
	if (!records)
		return -ENOMEM;

	/* Pin a bounded candidate set before taking ptrace/mm references. */
	rcu_read_lock();
	for_each_process(task) {
		if (!thread_group_leader(task) ||
		    strncmp(task->comm, request.comm, HWBP_V2_PROCESS_NAME_MAX))
			continue;
		get_task_struct(task);
		tasks[candidate_count++] = task;
		if (candidate_count == request.capacity)
			break;
	}
	rcu_read_unlock();

	for (index = 0; index < candidate_count; index++) {
		task = tasks[index];
		if (hwbp_task_is_live(task) &&
		    ptrace_may_access(task, PTRACE_MODE_ATTACH_REALCREDS)) {
			struct hwbp_v2_process_record *record = &records[count];

			record->pid = task_tgid_nr(task);
			record->starttime = hwbp_task_starttime(task);
			get_task_comm(record->comm, task);
			if (record->pid > 0 && record->starttime &&
			    !strncmp(record->comm, request.comm,
				     HWBP_V2_PROCESS_NAME_MAX))
				count++;
			else
				memset(record, 0, sizeof(*record));
		}
		put_task_struct(task);
	}
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		goto out;
	request.count = count;
	if (count && copy_to_user(u64_to_user_ptr(request.records_ptr), records,
				  (size_t)count * sizeof(*records))) {
		ret = -EFAULT;
		goto out;
	}
	if (copy_to_user(argp, &request, sizeof(request)))
		ret = -EFAULT;
	else
		ret = 0;
out:
	memzero_explicit(records,
			 (size_t)request.capacity * sizeof(*records));
	kfree(records);
	return ret;
}

static int hwbp_get_discovery_mm(struct hwbp_file_ctx *ctx, u64 session_id,
					 u64 target_id, pid_t *pid,
					 struct mm_struct **out_mm)
{
	struct hwbp_target *target;
	struct task_struct *task;
	struct mm_struct *mm;
	int ret;

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, session_id);
	if (ret)
		goto out_unlock;
	target = hwbp_find_target(ctx, target_id);
	if (!target) {
		ret = -ENOENT;
		goto out_unlock;
	}
	ret = hwbp_target_validate_locked(target, target->pid, 0);
	if (ret)
		goto out_unlock;
	task = target->task;
	get_task_struct(task);
	*pid = target->pid;
	mutex_unlock(&ctx->lock);
	if (!hwbp_task_is_live(task)) {
		ret = -ESTALE;
		goto out_task;
	}
	mm = get_task_mm(task);
	if (!mm) {
		ret = -ESTALE;
		goto out_task;
	}
	*out_mm = mm;
	ret = 0;
out_task:
	put_task_struct(task);
	return ret;
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static void hwbp_fill_map_record(struct hwbp_v2_map_record *record,
				 struct vm_area_struct *vma, char *path_buffer)
{
	char *path;
	char *basename;
	ssize_t length;

	record->start = vma->vm_start;
	record->end = vma->vm_end;
	if (vma->vm_flags & VM_READ)
		record->flags |= HWBP_V2_MAP_F_READ;
	if (vma->vm_flags & VM_WRITE)
		record->flags |= HWBP_V2_MAP_F_WRITE;
	if (vma->vm_flags & VM_EXEC)
		record->flags |= HWBP_V2_MAP_F_EXEC;
	if (vma->vm_flags & VM_SHARED)
		record->flags |= HWBP_V2_MAP_F_SHARED;
	if (!vma->vm_file)
		return;
	record->flags |= HWBP_V2_MAP_F_FILE;
	record->file_offset = (u64)vma->vm_pgoff << PAGE_SHIFT;
	path = d_path(&vma->vm_file->f_path, path_buffer, PATH_MAX);
	if (IS_ERR(path))
		return;
	basename = strrchr(path, '/');
	if (basename)
		basename++;
	else
		basename = path;
	length = strscpy(record->name, basename, sizeof(record->name));
	if (length >= 0)
		record->name_length = (u16)length;
	else
		memset(record->name, 0, sizeof(record->name));
}

static long hwbp_v2_target_maps(struct hwbp_file_ctx *ctx,
				void __user *argp)
{
	struct hwbp_v2_map_query request;
	struct hwbp_v2_map_record *records = NULL;
	struct mm_struct *mm = NULL;
	struct vm_area_struct *vma;
	struct vma_iterator vmi;
	char *path_buffer = NULL;
	pid_t pid = 0;
	u32 count = 0;
	long ret;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.session_id || !request.target_id || !request.records_ptr ||
	    !request.capacity || request.capacity > HWBP_V2_MAP_DISCOVER_MAX ||
	    request.next_after_start || request.count || request.flags ||
	    request.reserved[0] || request.reserved[1])
		return -EINVAL;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		return ret;
	records = kcalloc(request.capacity, sizeof(*records), GFP_KERNEL);
	path_buffer = kmalloc(PATH_MAX, GFP_KERNEL);
	if (!records || !path_buffer) {
		ret = -ENOMEM;
		goto out;
	}
	ret = hwbp_get_discovery_mm(ctx, request.session_id, request.target_id,
				    &pid, &mm);
	if (ret)
		goto out;
	mmap_read_lock(mm);
	vma_iter_init(&vmi, mm, request.after_start);
	for_each_vma(vmi, vma) {
		if (vma->vm_start <= request.after_start)
			continue;
		if (count == request.capacity) {
			request.next_after_start = records[count - 1].start;
			request.flags = HWBP_V2_MAP_RESULT_MORE;
			break;
		}
		hwbp_fill_map_record(&records[count], vma, path_buffer);
		count++;
	}
	mmap_read_unlock(mm);
	mmput(mm);
	mm = NULL;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		goto out;
	ret = hwbp_target_check(ctx, request.session_id, request.target_id, pid);
	if (ret)
		goto out;
	request.count = count;
	if (count && copy_to_user(u64_to_user_ptr(request.records_ptr), records,
				  (size_t)count * sizeof(*records))) {
		ret = -EFAULT;
		goto out;
	}
	if (copy_to_user(argp, &request, sizeof(request)))
		ret = -EFAULT;
	else
		ret = 0;
out:
	if (mm)
		mmput(mm);
	if (records) {
		memzero_explicit(records,
				 (size_t)request.capacity * sizeof(*records));
		kfree(records);
	}
	kfree(path_buffer);
	return ret;
}

static long hwbp_add_common(struct hwbp_file_ctx *ctx, pid_t tid, u32 type,
			    u64 addr, u32 len, u64 session_id, u64 target_id,
			    const struct hwbp_v2_capture_descriptor *captures,
			    u32 capture_count, u32 capture_data_size,
			    bool session_gated, void *request,
			    size_t request_size, u32 *request_id,
			    void __user *argp)
{
	struct perf_event_attr attr;
	struct task_struct *task = NULL;
	struct hwbp_slot *slot;
	void *hits;
	struct perf_event *event;
	u32 hit_record_size = capture_count ? sizeof(struct hwbp_hit_capture) :
					      sizeof(struct hwbp_hit);
	u32 id;
	bool schedule_maintenance = false;
	long ret;

	ret = hwbp_validate_breakpoint(tid, type, addr, len);
	if (ret)
		return ret;
	if (session_gated) {
		ret = hwbp_session_check(ctx, session_id);
		if (ret)
			return ret;
	}
	ret = hwbp_get_target_task(tid, &task);
	if (ret)
		return ret;

	hits = kvmalloc_array(HWBP_HIT_CAPACITY, hit_record_size,
			      GFP_KERNEL | __GFP_ZERO);
	if (!hits) {
		put_task_struct(task);
		return -ENOMEM;
	}

	mutex_lock(&ctx->lock);
	if (session_gated) {
		ret = hwbp_session_check_locked(ctx, session_id);
		if (ret)
			goto out_unlock_free;
		if (target_id) {
			struct hwbp_target *target =
				hwbp_find_target(ctx, target_id);

			ret = hwbp_target_validate_locked(target,
							 target ? target->pid : 0, 0);
			if (ret)
				goto out_unlock_free;
			if (!same_thread_group(task, target->task)) {
				ret = -EXDEV;
				goto out_unlock_free;
			}
		}
	}
	for (id = 0; id < HWBP_MAX_BREAKPOINTS; id++) {
		struct hwbp_slot *existing = &ctx->slots[id];

		if (existing->used && existing->kind == HWBP_SLOT_HARDWARE &&
		    existing->tid == tid &&
		    existing->addr == addr) {
			ret = -EEXIST;
			goto out_unlock_free;
		}
	}
	slot = hwbp_find_free_slot(ctx);
	if (!slot) {
		ret = -ENOSPC;
		goto out_unlock_free;
	}
	id = hwbp_allocate_id(ctx);
	if (!id) {
		ret = -ENOSPC;
		goto out_unlock_free;
	}

	memset(slot, 0, sizeof(*slot));
	spin_lock_init(&slot->hit_lock);
	slot->hits = hits;
	slot->task = task;
	slot->ctx = ctx;
	slot->id = id;
	slot->target_id = target_id;
	slot->tid = tid;
	slot->addr = addr;
	slot->type = type;
	slot->len = len;
	slot->hit_record_size = hit_record_size;
	slot->capture_count = capture_count;
	slot->capture_data_size = capture_data_size;
	slot->kind = HWBP_SLOT_HARDWARE;
	if (capture_count)
		memcpy(slot->captures, captures,
		       (size_t)capture_count * sizeof(*captures));
	slot->used = true;

	ptrace_breakpoint_init(&attr);
	attr.bp_addr = addr;
	attr.bp_len = len;
	attr.bp_type = type;
	attr.disabled = 1;
	event = register_user_hw_breakpoint(&attr, hwbp_capture_hit, slot, task);
	if (IS_ERR(event)) {
		ret = PTR_ERR(event);
		atomic64_inc(&hwbp_perf_register_failures);
		slot->event = NULL;
		hwbp_destroy_slot(slot, HWBP_RELEASE_ADD_ROLLBACK);
		goto out_unlock;
	}
	slot->event = event;
	atomic64_inc(&hwbp_perf_events_registered);
	*request_id = id;
	if (copy_to_user(argp, request, request_size)) {
		ret = -EFAULT;
		hwbp_destroy_slot(slot, HWBP_RELEASE_ADD_ROLLBACK);
		goto out_unlock;
	}
	schedule_maintenance = true;
	ret = 0;
	goto out_unlock;

out_unlock_free:
	memzero_explicit(hits, (size_t)HWBP_HIT_CAPACITY * hit_record_size);
	kvfree(hits);
	put_task_struct(task);
out_unlock:
	mutex_unlock(&ctx->lock);
	if (schedule_maintenance)
		mod_delayed_work(system_wq, &ctx->session_expiry_work,
				 msecs_to_jiffies(HWBP_REAP_INTERVAL_MS));
	return ret;
}

static long hwbp_add(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_config config;

	if (copy_from_user(&config, argp, sizeof(config)))
		return -EFAULT;
	if (config.version != HWBP_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (config.breakpoint_id || config.flags)
		return -EINVAL;
	return hwbp_add_common(ctx, config.tid, config.type, config.addr,
			       config.len, 0, 0, NULL, 0, 0, false, &config,
			       sizeof(config),
			       &config.breakpoint_id, argp);
}

static long hwbp_v2_bp_add(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_v2_bp_config config;

	if (copy_from_user(&config, argp, sizeof(config)))
		return -EFAULT;
	if (config.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (config.breakpoint_id || !config.session_id || config.flags ||
	    config.reserved)
		return -EINVAL;
	return hwbp_add_common(ctx, config.tid, config.type, config.addr,
			       config.len, config.session_id, config.target_id,
			       NULL, 0, 0, true,
			       &config,
			       sizeof(config), &config.breakpoint_id, argp);
}

static long hwbp_v2_bp_add_capture(struct hwbp_file_ctx *ctx,
				    void __user *argp)
{
	struct hwbp_v2_capture_descriptor
		descriptors[HWBP_V2_CAPTURE_MAX_ITEMS];
	struct hwbp_v2_bp_capture_config config;
	long ret;

	memset(descriptors, 0, sizeof(descriptors));
	if (copy_from_user(&config, argp, sizeof(config)))
		return -EFAULT;
	if (config.version != HWBP_V2_ABI_VERSION ||
	    config.size != sizeof(config))
		return -EPROTONOSUPPORT;
	if (config.breakpoint_id ||
	    config.capture_version != HWBP_V2_CAPTURE_VERSION ||
	    !config.session_id || !config.target_id || !config.descriptors_ptr ||
	    !config.descriptor_count ||
	    config.descriptor_count > HWBP_V2_CAPTURE_MAX_ITEMS ||
	    !config.capture_data_size ||
	    config.capture_data_size > HWBP_V2_CAPTURE_DATA_MAX || config.flags ||
	    config.reserved[0] || config.reserved[1])
		return -EINVAL;
	if (copy_from_user(descriptors, u64_to_user_ptr(config.descriptors_ptr),
			   (size_t)config.descriptor_count * sizeof(*descriptors)))
		return -EFAULT;
	ret = hwbp_validate_capture_descriptors(descriptors,
						 config.descriptor_count,
						 config.capture_data_size);
	if (ret)
		goto out;
	ret = hwbp_add_common(ctx, config.tid, config.type, config.addr,
			      config.len, config.session_id, config.target_id,
			      descriptors, config.descriptor_count,
			      config.capture_data_size, true, &config,
			      sizeof(config), &config.breakpoint_id, argp);
out:
	memzero_explicit(descriptors, sizeof(descriptors));
	memzero_explicit(&config, sizeof(config));
	return ret;
}

static int hwbp_control_from_user(struct hwbp_control *control,
				  void __user *argp, bool allow_zero_id)
{
	if (copy_from_user(control, argp, sizeof(*control)))
		return -EFAULT;
	if (control->version != HWBP_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (control->flags || control->reserved ||
	    (!allow_zero_id && !control->breakpoint_id) ||
	    (allow_zero_id && control->breakpoint_id))
		return -EINVAL;
	return 0;
}

static long hwbp_set_enabled_common(struct hwbp_file_ctx *ctx, u32 id,
				    u64 session_id, bool session_gated,
				    bool enabled, u32 expected_kind)
{
	struct hwbp_slot *slot;
	int ret;

	mutex_lock(&ctx->lock);
	if (session_gated) {
		ret = hwbp_session_check_locked(ctx, session_id);
		if (ret)
			goto out_unlock;
	}
	slot = hwbp_find_slot(ctx, id);
	if (!slot || slot->kind != expected_kind) {
		ret = -ENOENT;
		goto out_unlock;
	}
	if (enabled)
		perf_event_enable(slot->event);
	else
		perf_event_disable(slot->event);
	ret = 0;

out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static long hwbp_set_enabled(struct hwbp_file_ctx *ctx, void __user *argp,
			     bool enabled)
{
	struct hwbp_control control;
	int ret;

	ret = hwbp_control_from_user(&control, argp, false);
	if (ret)
		return ret;
	return hwbp_set_enabled_common(ctx, control.breakpoint_id, 0, false,
				       enabled, HWBP_SLOT_HARDWARE);
}

static int hwbp_v2_control_from_user(struct hwbp_v2_bp_control *control,
				     void __user *argp, bool allow_zero_id)
{
	if (copy_from_user(control, argp, sizeof(*control)))
		return -EFAULT;
	if (control->version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!control->session_id || control->flags || control->reserved0 ||
	    control->reserved[0] || control->reserved[1] ||
	    (!allow_zero_id && !control->breakpoint_id))
		return -EINVAL;
	return 0;
}

static long hwbp_v2_bp_set_enabled(struct hwbp_file_ctx *ctx,
				   void __user *argp, bool enabled)
{
	struct hwbp_v2_bp_control control;
	int ret;

	ret = hwbp_v2_control_from_user(&control, argp, false);
	if (ret)
		return ret;
	return hwbp_set_enabled_common(ctx, control.breakpoint_id,
				       control.session_id, true, enabled,
				       HWBP_SLOT_HARDWARE);
}

static long hwbp_clear(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_control control;
	int ret;

	ret = hwbp_control_from_user(&control, argp, true);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	hwbp_clear_kind_locked(ctx, HWBP_SLOT_HARDWARE,
			       HWBP_RELEASE_EXPLICIT);
	mutex_unlock(&ctx->lock);
	return 0;
}

static long hwbp_v2_bp_clear(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_v2_bp_control control;
	struct hwbp_slot *slot;
	int ret;

	ret = hwbp_v2_control_from_user(&control, argp, true);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, control.session_id);
	if (ret)
		goto out_unlock;
	if (!control.breakpoint_id) {
		hwbp_clear_kind_locked(ctx, HWBP_SLOT_HARDWARE,
				       HWBP_RELEASE_EXPLICIT);
	} else {
		slot = hwbp_find_slot(ctx, control.breakpoint_id);
		if (!slot || slot->kind != HWBP_SLOT_HARDWARE) {
			ret = -ENOENT;
			goto out_unlock;
		}
		hwbp_destroy_slot(slot, HWBP_RELEASE_EXPLICIT);
	}
	ret = 0;

out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static long hwbp_rename_process(void __user *argp)
{
	char comm[TASK_COMM_LEN] = { 0 };

	/* Match PR_SET_NAME: copy at most TASK_COMM_LEN - 1 and truncate. */
	if (strncpy_from_user(comm, argp, sizeof(comm) - 1) < 0)
		return -EFAULT;
	if (!comm[0])
		return -EINVAL;
	set_task_comm(current, comm);
	proc_comm_connector(current);
	return 0;
}

static long hwbp_get_hits_common(struct hwbp_file_ctx *ctx, u32 id,
				 u64 session_id, bool session_gated,
				     u64 after_sequence, u64 out_ptr,
				     u32 capacity, u32 record_size, u32 *request_count,
				     u64 *request_next_sequence,
				     u64 *request_oldest_sequence,
				     u64 *request_dropped, void *request,
				     size_t request_size, void __user *argp,
				     u32 expected_kind)
{
	void *output;
	struct hwbp_slot *slot;
	unsigned long irq_flags;
	u64 newest;
	u64 sequence;
	u32 count = 0;
	long ret = 0;

	if (session_gated) {
		ret = hwbp_session_check(ctx, session_id);
		if (ret)
			return ret;
	}
	output = kvcalloc(capacity, record_size, GFP_KERNEL);
	if (!output)
		return -ENOMEM;

	mutex_lock(&ctx->lock);
	if (session_gated) {
		ret = hwbp_session_check_locked(ctx, session_id);
		if (ret)
			goto out_unlock;
	}
	slot = hwbp_find_slot(ctx, id);
	if (!slot || slot->kind != expected_kind) {
		ret = -ENOENT;
		goto out_unlock;
	}
	if (slot->hit_record_size != record_size) {
		ret = -EMSGSIZE;
		goto out_unlock;
	}

	spin_lock_irqsave(&slot->hit_lock, irq_flags);
	newest = slot->next_sequence;
	*request_oldest_sequence = slot->oldest_sequence;
	*request_dropped = slot->dropped;
	sequence = after_sequence;
	if (sequence < slot->oldest_sequence && slot->oldest_sequence)
		sequence = slot->oldest_sequence - 1;
	while (sequence < newest && count < capacity) {
		struct hwbp_hit *hit;
		void *destination;

		sequence++;
		hit = hwbp_slot_hit(slot,
				     (u32)((sequence - 1) % HWBP_HIT_CAPACITY));
		if (hit->sequence != sequence)
			continue;
		destination = (u8 *)output + (size_t)count * record_size;
		memcpy(destination, hit, record_size);
		count++;
	}
	spin_unlock_irqrestore(&slot->hit_lock, irq_flags);

	*request_count = count;
	*request_next_sequence = count ?
		((struct hwbp_hit *)((u8 *)output +
		 (size_t)(count - 1) * record_size))->sequence : after_sequence;
	if (count && copy_to_user(u64_to_user_ptr(out_ptr), output,
				  (size_t)count * record_size)) {
		ret = -EFAULT;
		goto out_unlock;
	}
	if (copy_to_user(argp, request, request_size))
		ret = -EFAULT;

out_unlock:
	mutex_unlock(&ctx->lock);
	memzero_explicit(output, (size_t)capacity * record_size);
	kvfree(output);
	return ret;
}

static long hwbp_get_hits(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_get_hits request;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.breakpoint_id || !request.out_ptr || !request.capacity ||
	    request.capacity > HWBP_MAX_HITS_PER_READ || request.count ||
	    request.flags || request.reserved || request.next_sequence ||
	    request.oldest_sequence || request.dropped)
		return -EINVAL;
	return hwbp_get_hits_common(
		ctx, request.breakpoint_id, 0, false, request.after_sequence,
		request.out_ptr, request.capacity, sizeof(struct hwbp_hit),
		&request.count,
		&request.next_sequence, &request.oldest_sequence,
		&request.dropped, &request, sizeof(request), argp,
		HWBP_SLOT_HARDWARE);
}

static long hwbp_v2_bp_get_hits(struct hwbp_file_ctx *ctx,
				void __user *argp)
{
	struct hwbp_v2_get_hits request;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.breakpoint_id || !request.session_id || !request.out_ptr ||
	    !request.capacity ||
	    request.capacity > HWBP_V2_MAX_HITS_PER_READ || request.count ||
	    request.flags || request.reserved0 || request.next_sequence ||
	    request.oldest_sequence || request.dropped || request.reserved[0] ||
	    request.reserved[1])
		return -EINVAL;
	return hwbp_get_hits_common(
		ctx, request.breakpoint_id, request.session_id, true,
		request.after_sequence, request.out_ptr, request.capacity,
		sizeof(struct hwbp_hit),
		&request.count, &request.next_sequence,
		&request.oldest_sequence, &request.dropped, &request,
		sizeof(request), argp, HWBP_SLOT_HARDWARE);
}

static long hwbp_v2_bp_get_capture_hits(struct hwbp_file_ctx *ctx,
					void __user *argp)
{
	struct hwbp_v2_get_capture_hits request;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.breakpoint_id || !request.session_id || !request.out_ptr ||
	    !request.capacity ||
	    request.capacity > HWBP_V2_MAX_HITS_PER_READ || request.count ||
	    request.record_version != HWBP_V2_CAPTURE_HIT_VERSION ||
	    request.record_size != sizeof(struct hwbp_hit_capture) ||
	    request.flags || request.reserved0 || request.next_sequence ||
	    request.oldest_sequence || request.dropped || request.reserved[0] ||
	    request.reserved[1])
		return -EINVAL;
	return hwbp_get_hits_common(
		ctx, request.breakpoint_id, request.session_id, true,
		request.after_sequence, request.out_ptr, request.capacity,
		sizeof(struct hwbp_hit_capture), &request.count,
		&request.next_sequence, &request.oldest_sequence,
		&request.dropped, &request, sizeof(request), argp,
		HWBP_SLOT_HARDWARE);
}

static int hwbp_v2_sample_config_from_user(
	struct hwbp_v2_sample_config *config, void __user *argp)
{
	if (copy_from_user(config, argp, sizeof(*config)))
		return -EFAULT;
	if (config->version != HWBP_V2_ABI_VERSION ||
	    config->size != sizeof(*config))
		return -EPROTONOSUPPORT;
	if (config->sampler_id || config->tid <= 0 || !config->session_id ||
	    !config->target_id ||
	    config->period_ns < HWBP_V2_SAMPLE_PERIOD_MIN_NS ||
	    config->period_ns > HWBP_V2_SAMPLE_PERIOD_MAX_NS ||
	    config->flags & ~HWBP_V2_SAMPLE_CONFIG_F_PC_FILTER ||
	    config->reserved0 || config->reserved[0] || config->reserved[1])
		return -EINVAL;
	if (config->flags & HWBP_V2_SAMPLE_CONFIG_F_PC_FILTER) {
		if (!config->pc_start || config->pc_end <= config->pc_start)
			return -EINVAL;
	} else if (config->pc_start || config->pc_end) {
		return -EINVAL;
	}
	return 0;
}

static long hwbp_v2_sample_add(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_v2_sample_config config;
	struct perf_event_attr attr;
	struct task_struct *task = NULL;
	struct hwbp_target *target;
	struct hwbp_slot *slot;
	struct perf_event *event;
	void *samples;
	u32 id;
	bool schedule_maintenance = false;
	long ret;

	memset(&config, 0, sizeof(config));
	ret = hwbp_v2_sample_config_from_user(&config, argp);
	if (ret)
		return ret;
	ret = hwbp_get_target_task(config.tid, &task);
	if (ret)
		return ret;
	samples = kvmalloc_array(HWBP_HIT_CAPACITY,
					 sizeof(struct hwbp_v2_sample_record),
					 GFP_KERNEL | __GFP_ZERO);
	if (!samples) {
		put_task_struct(task);
		return -ENOMEM;
	}

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, config.session_id);
	if (ret)
		goto out_unlock_free;
	target = hwbp_find_target(ctx, config.target_id);
	ret = hwbp_target_validate_locked(target,
					 target ? target->pid : 0, 0);
	if (ret)
		goto out_unlock_free;
	if (!same_thread_group(task, target->task)) {
		ret = -EXDEV;
		goto out_unlock_free;
	}
	for (id = 0; id < HWBP_MAX_BREAKPOINTS; id++) {
		struct hwbp_slot *existing = &ctx->slots[id];

		if (existing->used && existing->kind == HWBP_SLOT_SOFTWARE_SAMPLE &&
		    existing->tid == config.tid &&
		    existing->pc_start == config.pc_start &&
		    existing->pc_end == config.pc_end &&
		    existing->period_ns == config.period_ns) {
			ret = -EEXIST;
			goto out_unlock_free;
		}
	}
	slot = hwbp_find_free_slot(ctx);
	if (!slot) {
		ret = -ENOSPC;
		goto out_unlock_free;
	}
	id = hwbp_allocate_id(ctx);
	if (!id) {
		ret = -ENOSPC;
		goto out_unlock_free;
	}
	memset(slot, 0, sizeof(*slot));
	spin_lock_init(&slot->hit_lock);
	slot->hits = samples;
	slot->task = task;
	slot->ctx = ctx;
	slot->id = id;
	slot->target_id = config.target_id;
	slot->tid = config.tid;
	slot->kind = HWBP_SLOT_SOFTWARE_SAMPLE;
	slot->period_ns = config.period_ns;
	slot->pc_start = config.pc_start;
	slot->pc_end = config.pc_end;
	slot->hit_record_size = sizeof(struct hwbp_v2_sample_record);
	slot->used = true;

	memset(&attr, 0, sizeof(attr));
	attr.type = PERF_TYPE_SOFTWARE;
	attr.size = sizeof(attr);
	attr.config = PERF_COUNT_SW_TASK_CLOCK;
	attr.sample_period = config.period_ns;
	attr.disabled = 1;
	attr.exclude_kernel = 1;
	attr.exclude_hv = 1;
	attr.inherit = 0;
	event = perf_event_create_kernel_counter(&attr, -1, task,
						hwbp_sample_hit, slot);
	if (IS_ERR(event)) {
		ret = PTR_ERR(event);
		atomic64_inc(&hwbp_perf_register_failures);
		slot->event = NULL;
		hwbp_destroy_slot(slot, HWBP_RELEASE_ADD_ROLLBACK);
		goto out_unlock;
	}
	slot->event = event;
	atomic64_inc(&hwbp_perf_events_registered);
	config.sampler_id = id;
	if (copy_to_user(argp, &config, sizeof(config))) {
		ret = -EFAULT;
		hwbp_destroy_slot(slot, HWBP_RELEASE_ADD_ROLLBACK);
		goto out_unlock;
	}
	schedule_maintenance = true;
	ret = 0;
	goto out_unlock;

out_unlock_free:
	memzero_explicit(samples,
			(size_t)HWBP_HIT_CAPACITY * sizeof(struct hwbp_v2_sample_record));
	kvfree(samples);
	put_task_struct(task);
out_unlock:
	mutex_unlock(&ctx->lock);
	if (schedule_maintenance)
		mod_delayed_work(system_wq, &ctx->session_expiry_work,
				 msecs_to_jiffies(HWBP_REAP_INTERVAL_MS));
	memzero_explicit(&config, sizeof(config));
	return ret;
}

static int hwbp_v2_sample_control_from_user(
	struct hwbp_v2_sample_control *control, void __user *argp,
	bool allow_zero_id)
{
	if (copy_from_user(control, argp, sizeof(*control)))
		return -EFAULT;
	if (control->version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!control->session_id ||
	    control->flags || control->reserved0 || control->reserved[0] ||
	    control->reserved[1] || (!allow_zero_id && !control->sampler_id))
		return -EINVAL;
	return 0;
}

static long hwbp_v2_sample_set_enabled(struct hwbp_file_ctx *ctx,
					void __user *argp, bool enabled)
{
	struct hwbp_v2_sample_control control;
	long ret;

	ret = hwbp_v2_sample_control_from_user(&control, argp, false);
	if (ret)
		return ret;
	return hwbp_set_enabled_common(ctx, control.sampler_id,
				       control.session_id, true, enabled,
				       HWBP_SLOT_SOFTWARE_SAMPLE);
}

static long hwbp_v2_sample_clear(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_v2_sample_control control;
	struct hwbp_slot *slot;
	long ret;
	u32 index;

	ret = hwbp_v2_sample_control_from_user(&control, argp, true);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, control.session_id);
	if (ret)
		goto out_unlock;
	if (!control.sampler_id) {
		for (index = 0; index < HWBP_MAX_BREAKPOINTS; index++)
			if (ctx->slots[index].used &&
			    ctx->slots[index].kind == HWBP_SLOT_SOFTWARE_SAMPLE)
				hwbp_destroy_slot(&ctx->slots[index],
						 HWBP_RELEASE_EXPLICIT);
	} else {
		slot = hwbp_find_slot(ctx, control.sampler_id);
		if (!slot || slot->kind != HWBP_SLOT_SOFTWARE_SAMPLE) {
			ret = -ENOENT;
			goto out_unlock;
		}
		hwbp_destroy_slot(slot, HWBP_RELEASE_EXPLICIT);
	}
	ret = 0;
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static long hwbp_v2_sample_get(struct hwbp_file_ctx *ctx, void __user *argp)
{
	struct hwbp_v2_get_samples request;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.sampler_id || !request.session_id || !request.out_ptr ||
	    !request.capacity || request.capacity > HWBP_V2_MAX_HITS_PER_READ ||
	    request.count || request.record_version !=
	    HWBP_V2_SAMPLE_RECORD_VERSION || request.record_size !=
	    sizeof(struct hwbp_v2_sample_record) || request.flags ||
	    request.reserved0 || request.next_sequence || request.oldest_sequence ||
	    request.dropped || request.reserved[0] || request.reserved[1])
		return -EINVAL;
	return hwbp_get_hits_common(ctx, request.sampler_id, request.session_id,
				   true, request.after_sequence, request.out_ptr,
				   request.capacity, sizeof(struct hwbp_v2_sample_record),
				   &request.count, &request.next_sequence,
				   &request.oldest_sequence, &request.dropped, &request,
				   sizeof(request), argp, HWBP_SLOT_SOFTWARE_SAMPLE);
}

static int hwbp_v2_observer_config_from_user(
	struct hwbp_v2_observer_config *config, void __user *argp)
{
	u32 known_flags = HWBP_V2_OBSERVER_CONFIG_F_TID_FILTER |
		HWBP_V2_OBSERVER_CONFIG_F_CONFIGURED_RANGE |
		HWBP_V2_OBSERVER_CONFIG_F_TRIGGER_RANGE |
		HWBP_V2_OBSERVER_CONFIG_F_STACK_CAPTURE;

	if (copy_from_user(config, argp, sizeof(*config)))
		return -EFAULT;
	if (config->version != HWBP_V2_ABI_VERSION ||
	    config->size != sizeof(*config))
		return -EPROTONOSUPPORT;
	if (config->observer_id || config->pid <= 0 ||
	    !config->session_id || !config->target_id ||
	    !config->expected_starttime || config->flags & ~known_flags ||
	    config->reserved)
		return -EINVAL;
	if (config->flags & HWBP_V2_OBSERVER_CONFIG_F_TID_FILTER) {
		if (config->tid <= 0)
			return -EINVAL;
	} else if (config->tid) {
		return -EINVAL;
	}
	if (config->flags & HWBP_V2_OBSERVER_CONFIG_F_CONFIGURED_RANGE) {
		if (!config->configured_start ||
		    config->configured_end <= config->configured_start)
			return -EINVAL;
	} else if (config->configured_start || config->configured_end) {
		return -EINVAL;
	}
	if (config->flags & HWBP_V2_OBSERVER_CONFIG_F_TRIGGER_RANGE) {
		if (!config->trigger_start ||
		    config->trigger_end <= config->trigger_start)
			return -EINVAL;
	} else if (config->trigger_start || config->trigger_end) {
		return -EINVAL;
	}
	if (config->flags & HWBP_V2_OBSERVER_CONFIG_F_STACK_CAPTURE) {
		if (!config->stack_size ||
		    config->stack_size > HWBP_V2_OBSERVER_STACK_DATA_MAX ||
		    config->stack_offset > HWBP_V2_OBSERVER_STACK_OFFSET_MAX -
				   config->stack_size)
			return -EINVAL;
	} else if (config->stack_offset || config->stack_size) {
		return -EINVAL;
	}
	return 0;
}

static long hwbp_v2_observer_add(struct hwbp_file_ctx *ctx,
				 void __user *argp)
{
	struct hwbp_v2_observer_config config;
	struct hwbp_v2_observer_record *records;
	struct task_struct *task = NULL;
	struct hwbp_target *target;
	u32 id;
	long ret;

	memset(&config, 0, sizeof(config));
	ret = hwbp_v2_observer_config_from_user(&config, argp);
	if (ret)
		return ret;
	if (config.tid) {
		ret = hwbp_get_target_task(config.tid, &task);
		if (ret)
			return ret;
	}
	records = kvmalloc_array(HWBP_V2_OBSERVER_CAPACITY,
				 sizeof(*records), GFP_KERNEL | __GFP_ZERO);
	if (!records) {
		if (task)
			put_task_struct(task);
		return -ENOMEM;
	}

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, config.session_id);
	if (ret)
		goto out_unlock_free;
	target = hwbp_find_target(ctx, config.target_id);
	ret = hwbp_target_validate_locked(target, config.pid,
					 config.expected_starttime);
	if (ret)
		goto out_unlock_free;
	if (task && !same_thread_group(task, target->task)) {
		ret = -EXDEV;
		goto out_unlock_free;
	}
	if (ctx->observer.used || rcu_access_pointer(hwbp_observer_owner)) {
		ret = -EEXIST;
		goto out_unlock_free;
	}
	id = ++ctx->next_observer_id;
	if (!id)
		id = ++ctx->next_observer_id;
	memset(&ctx->observer, 0, sizeof(ctx->observer));
	spin_lock_init(&ctx->observer.lock);
	ctx->observer.records = records;
	ctx->observer.target_id = config.target_id;
	ctx->observer.starttime = target->starttime;
	ctx->observer.configured_start = config.configured_start;
	ctx->observer.configured_end = config.configured_end;
	ctx->observer.trigger_start = config.trigger_start;
	ctx->observer.trigger_end = config.trigger_end;
	ctx->observer.id = id;
	ctx->observer.flags = config.flags;
	ctx->observer.stack_offset = config.stack_offset;
	ctx->observer.stack_size = config.stack_size;
	ctx->observer.record_version = config.stack_size ?
		HWBP_V2_OBSERVER_RECORD_VERSION_STACK :
		HWBP_V2_OBSERVER_RECORD_VERSION;
	ctx->observer.record_size = config.stack_size ?
		HWBP_V2_OBSERVER_RECORD_SIZE_V2 :
		HWBP_V2_OBSERVER_RECORD_SIZE_V1;
	ctx->observer.pid = config.pid;
	ctx->observer.tid = config.tid;
	ctx->observer.used = true;
	rcu_assign_pointer(hwbp_observer_owner, ctx);
	config.observer_id = id;
	if (copy_to_user(argp, &config, sizeof(config))) {
		hwbp_observer_clear_locked(ctx);
		ret = -EFAULT;
	} else {
		records = NULL;
		ret = 0;
	}
	mutex_unlock(&ctx->lock);
	if (task)
		put_task_struct(task);
	return ret;

out_unlock_free:
	mutex_unlock(&ctx->lock);
	memzero_explicit(records,
			 (size_t)HWBP_V2_OBSERVER_CAPACITY * sizeof(*records));
	kvfree(records);
	if (task)
		put_task_struct(task);
	return ret;
}

static int hwbp_v2_observer_control_from_user(
	struct hwbp_v2_observer_control *control, void __user *argp,
	bool allow_zero_id)
{
	if (copy_from_user(control, argp, sizeof(*control)))
		return -EFAULT;
	if (control->version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!control->session_id || control->flags || control->reserved0 ||
	    control->reserved[0] || control->reserved[1] ||
	    (!allow_zero_id && !control->observer_id))
		return -EINVAL;
	return 0;
}

static long hwbp_v2_observer_set_enabled(struct hwbp_file_ctx *ctx,
					 void __user *argp, bool enabled)
{
	struct hwbp_v2_observer_control control;
	struct hwbp_target *target;
	long ret;

	ret = hwbp_v2_observer_control_from_user(&control, argp, false);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, control.session_id);
	if (ret)
		goto out_unlock;
	if (!ctx->observer.used || ctx->observer.id != control.observer_id) {
		ret = -ENOENT;
		goto out_unlock;
	}
	target = hwbp_find_target(ctx, ctx->observer.target_id);
	ret = hwbp_target_validate_locked(target, ctx->observer.pid,
					 ctx->observer.starttime);
	if (!ret)
		WRITE_ONCE(ctx->observer.enabled, enabled);
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static long hwbp_v2_observer_clear(struct hwbp_file_ctx *ctx,
				   void __user *argp)
{
	struct hwbp_v2_observer_control control;
	long ret;

	ret = hwbp_v2_observer_control_from_user(&control, argp, true);
	if (ret)
		return ret;
	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, control.session_id);
	if (ret)
		goto out_unlock;
	if (control.observer_id &&
	    (!ctx->observer.used ||
	     ctx->observer.id != control.observer_id)) {
		ret = -ENOENT;
		goto out_unlock;
	}
	hwbp_observer_clear_locked(ctx);
	ret = 0;
out_unlock:
	mutex_unlock(&ctx->lock);
	return ret;
}

static long hwbp_v2_observer_get(struct hwbp_file_ctx *ctx,
				 void __user *argp)
{
	struct hwbp_v2_get_observer request;
	struct hwbp_observer *observer;
	struct hwbp_target *target;
	unsigned long irq_flags;
	u64 newest;
	u64 sequence;
	u64 last_sequence;
	u8 *output = NULL;
	u32 record_size = 0;
	u32 count = 0;
	long ret;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (!request.observer_id || !request.session_id || !request.out_ptr ||
	    !request.capacity || request.capacity > HWBP_V2_MAX_HITS_PER_READ ||
	    request.count || request.flags || request.reserved0 ||
	    request.next_sequence || request.oldest_sequence ||
	    request.dropped || request.reserved[0] || request.reserved[1])
		return -EINVAL;
	if (!((request.record_version == HWBP_V2_OBSERVER_RECORD_VERSION &&
	       request.record_size == HWBP_V2_OBSERVER_RECORD_SIZE_V1) ||
	      (request.record_version ==
			 HWBP_V2_OBSERVER_RECORD_VERSION_STACK &&
	       request.record_size == HWBP_V2_OBSERVER_RECORD_SIZE_V2)))
		return -EINVAL;

	mutex_lock(&ctx->lock);
	ret = hwbp_session_check_locked(ctx, request.session_id);
	if (ret)
		goto out_unlock;
	observer = &ctx->observer;
	if (!observer->used || observer->id != request.observer_id) {
		ret = -ENOENT;
		goto out_unlock;
	}
	target = hwbp_find_target(ctx, observer->target_id);
	ret = hwbp_target_validate_locked(target, observer->pid,
					 observer->starttime);
	if (ret)
		goto out_unlock;
	if (request.record_version != observer->record_version ||
	    request.record_size != observer->record_size) {
		ret = -EINVAL;
		goto out_unlock;
	}
	record_size = observer->record_size;
	output = kvcalloc(request.capacity, record_size, GFP_KERNEL);
	if (!output) {
		ret = -ENOMEM;
		goto out_unlock;
	}
	spin_lock_irqsave(&observer->lock, irq_flags);
	newest = observer->next_sequence;
	request.oldest_sequence = observer->oldest_sequence;
	request.dropped = observer->dropped;
	sequence = request.after_sequence;
	if (sequence < observer->oldest_sequence && observer->oldest_sequence)
		sequence = observer->oldest_sequence - 1;
	last_sequence = request.after_sequence;
	while (sequence < newest && count < request.capacity) {
		struct hwbp_v2_observer_record *record;

		sequence++;
		record = &observer->records[(sequence - 1) %
					    HWBP_V2_OBSERVER_CAPACITY];
		if (record->sequence != sequence)
			continue;
		memcpy(output + (size_t)count * record_size, record,
		       record_size);
		last_sequence = sequence;
		count++;
	}
	spin_unlock_irqrestore(&observer->lock, irq_flags);
	request.count = count;
	request.next_sequence = count ? last_sequence :
					 request.after_sequence;
	if (count && copy_to_user(u64_to_user_ptr(request.out_ptr), output,
				  (size_t)count * record_size)) {
		ret = -EFAULT;
		goto out_unlock;
	}
	ret = copy_to_user(argp, &request, sizeof(request)) ? -EFAULT : 0;
out_unlock:
	mutex_unlock(&ctx->lock);
	if (output) {
		memzero_explicit(output,
				 (size_t)request.capacity * record_size);
		kvfree(output);
	}
	return ret;
}

static long hwbp_v2_query(void __user *argp)
{
	struct hwbp_v2_query query;

	if (copy_from_user(&query, argp, sizeof(query)))
		return -EFAULT;
	if (query.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (query.size != sizeof(query) || query.features ||
	    query.max_breakpoints || query.hit_capacity ||
	    query.max_hits_per_read || query.max_batch_items ||
	    query.max_item_size || query.max_batch_data || query.min_lease_ms ||
	    query.default_lease_ms || query.max_lease_ms ||
	    query.hit_record_version || query.flags || query.max_targets ||
	    query.reserved[0] || query.reserved[1])
		return -EINVAL;

	query.features = HWBP_V2_BASE_FEATURES;
	query.features |= HWBP_V2_DISCOVERY_FEATURES;
	query.features |= HWBP_V2_FEATURE_ATOMIC_HIT_MEMORY;
	query.features |= HWBP_V2_FEATURE_SOFTWARE_SAMPLING;
	query.features |= HWBP_V2_FEATURE_PTRACE_OBSERVER;
query.features |= HWBP_V2_FEATURE_OBSERVER_STACK_CAPTURE;
	query.max_breakpoints = HWBP_MAX_BREAKPOINTS;
	query.hit_capacity = HWBP_HIT_CAPACITY;
	query.max_hits_per_read = HWBP_V2_MAX_HITS_PER_READ;
#if IS_ENABLED(CONFIG_ANDROID_HWBP_MEM_READ)
	query.features |= HWBP_V2_MEM_FEATURES;
	query.features |= HWBP_V2_FEATURE_MEM_FOLLOW_PAGE;
	query.max_batch_items = HWBP_V2_MEM_BATCH_MAX;
	query.max_item_size = HWBP_V2_MEM_ITEM_MAX;
	query.max_batch_data = HWBP_V2_MEM_BATCH_DATA_MAX;
#endif
	query.min_lease_ms = HWBP_V2_SESSION_MIN_LEASE_MS;
	query.default_lease_ms = HWBP_V2_SESSION_DEFAULT_LEASE_MS;
	query.max_lease_ms = HWBP_V2_SESSION_MAX_LEASE_MS;
	query.hit_record_version = HWBP_ABI_VERSION;
	query.max_targets = HWBP_MAX_TARGETS;
	if (copy_to_user(argp, &query, sizeof(query)))
		return -EFAULT;
	return 0;
}

#if IS_ENABLED(CONFIG_ANDROID_HWBP_MEM_READ)
static int hwbp_get_process_mm(struct hwbp_file_ctx *ctx, u64 session_id,
			       pid_t pid, u64 target_id,
			       bool require_current_mm,
			       struct mm_struct **out_mm)
{
	struct task_struct *task = NULL;
	struct mm_struct *mm;
	int ret = 0;

	if (target_id) {
		struct hwbp_target *target;

		mutex_lock(&ctx->lock);
		ret = hwbp_session_check_locked(ctx, session_id);
		if (ret)
			goto out_unlock;
		target = hwbp_find_target(ctx, target_id);
		ret = hwbp_target_validate_locked(target, pid, 0);
		if (ret)
			goto out_unlock;
		task = target->task;
		get_task_struct(task);
out_unlock:
		mutex_unlock(&ctx->lock);
		if (ret)
			return ret;
	} else {
		task = find_get_task_by_vpid(pid);
		if (!task)
			return -ESRCH;
	}
	if (!hwbp_task_is_live(task)) {
		ret = target_id ? -ESTALE : -ESRCH;
		goto out_task;
	}
	if ((target_id && !thread_group_leader(task)) ||
	    (!target_id && task_tgid_nr(task) != pid)) {
		ret = target_id ? -ESTALE : -EINVAL;
		goto out_task;
	}
	if (!ptrace_may_access(task, PTRACE_MODE_ATTACH_REALCREDS)) {
		ret = -EACCES;
		goto out_task;
	}

	mm = get_task_mm(task);
	if (!mm) {
		ret = target_id ? -ESTALE : -EINVAL;
		goto out_task;
	}

	if (require_current_mm) {
		struct hwbp_target *target;
		struct mm_struct *current_mm;

		mutex_lock(&ctx->lock);
		ret = hwbp_session_check_locked(ctx, session_id);
		if (!ret) {
			target = hwbp_find_target(ctx, target_id);
			ret = hwbp_target_validate_locked(target, pid, 0);
			if (!ret && target->task != task)
				ret = -ESTALE;
		}
		if (!ret) {
			task_lock(task);
			current_mm = task->mm;
			if (current_mm != mm)
				ret = -ESTALE;
			task_unlock(task);
		}
		mutex_unlock(&ctx->lock);
		if (ret) {
			mmput(mm);
			goto out_task;
		}
	}

	*out_mm = mm;

out_task:
	put_task_struct(task);
	return ret;
}

static int hwbp_validate_mem_items(const struct hwbp_v2_mem_batch *request,
				   const struct hwbp_v2_mem_item *items,
				   u32 *data_size)
{
	u32 offset = 0;
	u32 i;

	for (i = 0; i < request->count; i++) {
		u64 end_addr;
		u32 end_offset;

		if (!items[i].addr || !items[i].size ||
		    items[i].size > HWBP_V2_MEM_ITEM_MAX)
			return -EMSGSIZE;
		/* Canonical packed offsets prevent overlaps and ambiguous output. */
		if (items[i].data_offset != offset)
			return -EINVAL;
		if (check_add_overflow(items[i].addr, (u64)items[i].size,
				       &end_addr) ||
		    check_add_overflow(offset, items[i].size, &end_offset))
			return -EOVERFLOW;
		if (end_offset > request->data_capacity)
			return -ENOSPC;
		offset = end_offset;
	}
	*data_size = offset;
	return 0;
}

static long hwbp_v2_mem_batch_read(struct hwbp_file_ctx *ctx,
				   void __user *argp)
{
	struct hwbp_v2_mem_batch request;
	struct hwbp_v2_mem_item *items = NULL;
	struct mm_struct *mm = NULL;
	struct vm_area_struct *vma;
	struct page *page = NULL;
	u8 *data = NULL;
	s32 *status = NULL;
	void *kaddr;
	unsigned long item_addr;
	int item_nr;
	u32 data_size;
	u32 i;
	long ret;
	bool mode1;
	bool mode1_mmap_locked = false;

	if (copy_from_user(&request, argp, sizeof(request)))
		return -EFAULT;
	if (request.version != HWBP_V2_ABI_VERSION)
		return -EPROTONOSUPPORT;
	if (request.flags & ~HWBP_V2_MEM_READ_MODE_MASK)
		return -EINVAL;
	if (request.pid <= 0 || !request.session_id || !request.items_ptr ||
	    !request.data_ptr || !request.status_ptr || !request.count ||
	    request.count > HWBP_V2_MEM_BATCH_MAX || !request.data_capacity ||
	    request.data_capacity > HWBP_V2_MEM_BATCH_DATA_MAX ||
	    request.completed || request.reserved)
		return -EINVAL;
	mode1 = request.flags == HWBP_V2_MEM_READ_MODE_FOLLOW_PAGE;
	if (mode1 && !request.target_id)
		return -EINVAL;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		return ret;

	items = kcalloc(request.count, sizeof(*items), GFP_KERNEL);
	status = kcalloc(request.count, sizeof(*status), GFP_KERNEL);
	data = kvzalloc(request.data_capacity, GFP_KERNEL);
	if (!items || !status || !data) {
		ret = -ENOMEM;
		goto out_free;
	}
	if (copy_from_user(items, u64_to_user_ptr(request.items_ptr),
			   (size_t)request.count * sizeof(*items))) {
		ret = -EFAULT;
		goto out_free;
	}
	ret = hwbp_validate_mem_items(&request, items, &data_size);
	if (ret)
		goto out_free;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		goto out_free;
	ret = hwbp_get_process_mm(ctx, request.session_id, request.pid,
				  request.target_id, mode1, &mm);
	if (ret)
		goto out_free;

	for (i = 0; i < request.count; i++) {
		ret = hwbp_session_check(ctx, request.session_id);
		if (ret)
			goto out_mm;
		if (mode1 && fatal_signal_pending(current)) {
			ret = -EINTR;
			goto out_mm;
		}

		if (mode1) {
			/*
			 * Mode 1: page-resident only. No fault-in (no
			 * FOLL_WRITE, no FOLL_FORCE), no pmd split, no fallback.
			 * The item must lie inside one PAGE_SIZE page.
			 */
			item_addr = (unsigned long)untagged_addr(
				(uintptr_t)items[i].addr);
			if (!items[i].size || items[i].size > PAGE_SIZE ||
			    (item_addr & ~PAGE_MASK) + items[i].size >
				    PAGE_SIZE) {
				status[i] = -EINVAL;
				goto next_item;
			}
			/*
			 * Hold mmap_lock only for this item, after session/signal
			 * whole-batch checks, so the loop never nests mmap_lock -> ctx.
			 */
			if (mmap_read_lock_killable(mm)) {
				ret = -EINTR;
				goto out_mm;
			}
			mode1_mmap_locked = true;

			/* F5 state table: classify from the VMA, not from GUP errno */
			vma = find_vma(mm, item_addr);
			if (!vma || vma->vm_start > item_addr) {
				status[i] = -ENOENT;
				goto next_item;
			}
			if (vma->vm_flags & (VM_PFNMAP | VM_IO | VM_MIXEDMAP)) {
				status[i] = -EFAULT;
				goto next_item;
			}
			if (is_vm_hugetlb_page(vma)) {
				status[i] = -EOPNOTSUPP;
				goto next_item;
			}
			if (!(vma->vm_flags & VM_READ) ||
			    !arch_vma_access_permitted(vma, false, false, true)) {
				status[i] = -EFAULT;
				goto next_item;
			}

			page = follow_page(vma, item_addr,
					   FOLL_GET | FOLL_NOFAULT);
			if (!page) {
				/* VMA exists but no PTE: not resident */
				status[i] = -EFAULT;
				goto next_item;
			}
			if (IS_ERR(page)) {
				long err = PTR_ERR(page);

				page = NULL;
				status[i] = (err == -EEXIST) ? -EOPNOTSUPP :
					    (s32)err;
				goto next_item;
			}
			if (PageCompound(page)) {
				put_page(page);
				page = NULL;
				status[i] = -EOPNOTSUPP;
				goto next_item;
			}
			if (is_zone_device_page(page)) {
				put_page(page);
				page = NULL;
				status[i] = -EOPNOTSUPP;
				goto next_item;
			}
			if (PageReserved(page)) {
				put_page(page);
				page = NULL;
				status[i] = -EFAULT;
				goto next_item;
			}
			kaddr = kmap_local_page(page);
			/*
			 * F1: 'data' is a kvzalloc'd kernel staging buffer, not a
			 * user address. Copy kernel-to-kernel here; the single
			 * usercopy to request.data_ptr stays on the common output
			 * path after the final session/target/identity checks.
			 */
			memcpy(data + items[i].data_offset,
			       kaddr + (item_addr & ~PAGE_MASK),
			       items[i].size);
			status[i] = (s32)items[i].size;
			kunmap_local(kaddr);
			put_page(page);
			page = NULL;
			goto next_item;
		}

		item_nr = access_remote_vm(mm, (unsigned long)items[i].addr,
					   data + items[i].data_offset,
					   items[i].size, FOLL_FORCE);
		/* mode 0 keeps the historic normalization */
		status[i] = item_nr > 0 ? item_nr : -EIO;
next_item:
		if (mode1_mmap_locked) {
			mmap_read_unlock(mm);
			mode1_mmap_locked = false;
		}
		request.completed++;
	}

	/*
	 * F4 commit point: the batch mm must still be the bound task's current
	 * mm. exec or exit fails the whole batch and the staging buffer is
	 * discarded instead of being handed to the caller.
	 */
	if (mode1) {
		struct hwbp_target *ctarget;
		struct mm_struct *now_mm;
		int cret;

		mutex_lock(&ctx->lock);
		cret = hwbp_session_check_locked(ctx, request.session_id);
		if (!cret) {
			ctarget = hwbp_find_target(ctx, request.target_id);
			cret = hwbp_target_validate_locked(ctarget,
							   request.pid, 0);
		}
		if (!cret) {
			task_lock(ctarget->task);
			now_mm = ctarget->task->mm;
			if (now_mm != mm)
				cret = -ESTALE;
			task_unlock(ctarget->task);
		}
		mutex_unlock(&ctx->lock);

		if (cret) {
			ret = cret;
			goto out_mm;
		}
	}
	mmput(mm);
	mm = NULL;
	ret = hwbp_session_check(ctx, request.session_id);
	if (ret)
		goto out_free;
	ret = hwbp_target_check(ctx, request.session_id, request.target_id,
				request.pid);
	if (ret)
		goto out_free;

	if (data_size &&
	    copy_to_user(u64_to_user_ptr(request.data_ptr), data, data_size)) {
		ret = -EFAULT;
		goto out_free;
	}
	if (copy_to_user(u64_to_user_ptr(request.status_ptr), status,
			 (size_t)request.count * sizeof(*status)) ||
	    copy_to_user(argp, &request, sizeof(request))) {
		ret = -EFAULT;
		goto out_free;
	}
	ret = 0;

out_mm:
	if (mode1_mmap_locked)
		mmap_read_unlock(mm);
	if (mm)
		mmput(mm);
out_free:
	kvfree(data);
	kfree(status);
	kfree(items);
	return ret;
}
#endif

static long hwbp_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct hwbp_file_ctx *ctx = file->private_data;
	void __user *argp = (void __user *)arg;

	if (!ctx)
		return -EIO;
	if (!capable(CAP_SYS_PTRACE))
		return -EPERM;

	switch (cmd) {
	case HWBP_V2_QUERY:
		return hwbp_v2_query(argp);
	case HWBP_V2_SESSION_BEGIN:
		return hwbp_v2_session_begin(ctx, argp);
	case HWBP_V2_SESSION_RENEW:
		return hwbp_v2_session_renew(ctx, argp);
	case HWBP_V2_SESSION_REVOKE:
		return hwbp_v2_session_revoke(ctx, argp);
	case HWBP_V2_TARGET_OPEN:
		return hwbp_v2_target_open(ctx, argp);
	case HWBP_V2_TARGET_VALIDATE:
		return hwbp_v2_target_validate(ctx, argp);
	case HWBP_V2_TARGET_CLOSE:
		return hwbp_v2_target_close(ctx, argp);
	case HWBP_V2_PROCESS_FIND:
		return hwbp_v2_process_find(ctx, argp);
	case HWBP_V2_TARGET_MAPS:
		return hwbp_v2_target_maps(ctx, argp);
#if IS_ENABLED(CONFIG_ANDROID_HWBP_MEM_READ)
	case HWBP_V2_MEM_BATCH_READ:
		return hwbp_v2_mem_batch_read(ctx, argp);
#endif
	case HWBP_V2_BP_ADD:
		return hwbp_v2_bp_add(ctx, argp);
	case HWBP_V2_BP_ADD_CAPTURE:
		return hwbp_v2_bp_add_capture(ctx, argp);
	case HWBP_V2_BP_ENABLE:
		return hwbp_v2_bp_set_enabled(ctx, argp, true);
	case HWBP_V2_BP_DISABLE:
		return hwbp_v2_bp_set_enabled(ctx, argp, false);
	case HWBP_V2_BP_CLEAR:
		return hwbp_v2_bp_clear(ctx, argp);
	case HWBP_V2_BP_GET_HITS:
		return hwbp_v2_bp_get_hits(ctx, argp);
	case HWBP_V2_BP_GET_CAPTURE_HITS:
		return hwbp_v2_bp_get_capture_hits(ctx, argp);
	case HWBP_V2_SAMPLE_ADD:
		return hwbp_v2_sample_add(ctx, argp);
	case HWBP_V2_SAMPLE_ENABLE:
		return hwbp_v2_sample_set_enabled(ctx, argp, true);
	case HWBP_V2_SAMPLE_DISABLE:
		return hwbp_v2_sample_set_enabled(ctx, argp, false);
	case HWBP_V2_SAMPLE_CLEAR:
		return hwbp_v2_sample_clear(ctx, argp);
	case HWBP_V2_SAMPLE_GET:
		return hwbp_v2_sample_get(ctx, argp);
	case HWBP_V2_OBSERVER_ADD:
		return hwbp_v2_observer_add(ctx, argp);
	case HWBP_V2_OBSERVER_ENABLE:
		return hwbp_v2_observer_set_enabled(ctx, argp, true);
	case HWBP_V2_OBSERVER_DISABLE:
		return hwbp_v2_observer_set_enabled(ctx, argp, false);
	case HWBP_V2_OBSERVER_CLEAR:
		return hwbp_v2_observer_clear(ctx, argp);
	case HWBP_V2_OBSERVER_GET:
		return hwbp_v2_observer_get(ctx, argp);
	case HWBP_OP_ADD:
		return hwbp_add(ctx, argp);
	case HWBP_OP_GET_HITS:
		return hwbp_get_hits(ctx, argp);
	case HWBP_OP_ENABLE:
		return hwbp_set_enabled(ctx, argp, true);
	case HWBP_OP_CLEAR:
		return hwbp_clear(ctx, argp);
	case HWBP_OP_RENAME_PROCESS:
		return hwbp_rename_process(argp);
	case HWBP_OP_DISABLE:
		return hwbp_set_enabled(ctx, argp, false);
	default:
		return -ENOTTY;
	}
}

static int hwbp_open(struct inode *inode, struct file *file)
{
	struct hwbp_file_ctx *ctx;
	int ret;

	if (!capable(CAP_SYS_PTRACE))
		return -EPERM;
	if (atomic_cmpxchg(&hwbp_opened, 0, 1))
		return -EBUSY;
	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx) {
		atomic_set(&hwbp_opened, 0);
		return -ENOMEM;
	}
	mutex_init(&ctx->lock);
	INIT_DELAYED_WORK(&ctx->session_expiry_work,
			  hwbp_session_expiry_work);
	init_waitqueue_head(&ctx->hit_wait);
	atomic64_set(&ctx->hit_generation, 0);
	atomic64_set(&ctx->poll_generation, 0);
	file->private_data = ctx;
	ret = nonseekable_open(inode, file);
	if (ret) {
		file->private_data = NULL;
		kfree(ctx);
		atomic_set(&hwbp_opened, 0);
	}
	return ret;
}

static int hwbp_release(struct inode *inode, struct file *file)
{
	struct hwbp_file_ctx *ctx = file->private_data;

	(void)inode;
	if (!ctx)
		return 0;
	cancel_delayed_work_sync(&ctx->session_expiry_work);
	mutex_lock(&ctx->lock);
	hwbp_session_clear_locked(ctx, false, HWBP_RELEASE_FILE_CLOSE);
	mutex_unlock(&ctx->lock);
	file->private_data = NULL;
	kfree_sensitive(ctx);
	atomic_set(&hwbp_opened, 0);
	return 0;
}

static __poll_t hwbp_poll(struct file *file, poll_table *wait)
{
	struct hwbp_file_ctx *ctx = file->private_data;
	u64 generation;
	u64 previous;

	if (!ctx)
		return EPOLLERR;
	poll_wait(file, &ctx->hit_wait, wait);
	generation = (u64)atomic64_read(&ctx->hit_generation);
	previous = (u64)atomic64_xchg(&ctx->poll_generation, generation);
	if (generation != previous)
		return EPOLLIN | EPOLLRDNORM;
	return 0;
}

static const struct file_operations hwbp_fops = {
	.owner = THIS_MODULE,
	.open = hwbp_open,
	.release = hwbp_release,
	.unlocked_ioctl = hwbp_ioctl,
	.compat_ioctl = hwbp_ioctl,
	.poll = hwbp_poll,
	.llseek = no_llseek,
};

static struct miscdevice hwbp_misc_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = hwbp_device_name,
	.fops = &hwbp_fops,
	.mode = 0600,
};

static int __init hwbp_init(void)
{
	u32 attempt;
	int ret = -EAGAIN;

	for (attempt = 0; attempt < HWBP_REGISTER_ATTEMPTS; attempt++) {
		ret = hwbp_generate_device_name();
		if (ret)
			break;
		ret = misc_register(&hwbp_misc_device);
		if (!ret)
			return 0;
		if (ret != -EEXIST)
			break;
	}

	pr_err("hwbp: randomized misc device registration failed: %d\n", ret);
	return ret;
}

static void __exit hwbp_exit(void)
{
	misc_deregister(&hwbp_misc_device);
}

module_init(hwbp_init);
module_exit(hwbp_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Neno-Ksu-GKI");
MODULE_DESCRIPTION("ARM64 hardware-breakpoint and read-only memory broker");
MODULE_VERSION("2.0");
