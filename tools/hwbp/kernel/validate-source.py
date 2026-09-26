#!/usr/bin/env python3
"""Validate security and concurrency invariants of the unified HWBP source."""

from __future__ import annotations

import pathlib
import sys


def extract_function(source: str, name: str) -> str:
    marker = f"{name}("
    search_from = 0
    while True:
        start = source.find(marker, search_from)
        if start < 0:
            raise AssertionError(f"missing function: {name}")
        brace = source.find("{", start)
        semicolon = source.find(";", start)
        if brace >= 0 and (semicolon < 0 or brace < semicolon):
            break
        search_from = start + len(marker)
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace : index + 1]
    raise AssertionError(f"unterminated body: {name}")


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def main() -> int:
    root = pathlib.Path(__file__).resolve().parent
    source_path = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else root / "hwbp.c"
    uapi_path = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else root / "hwbp_uapi.h"
    source = source_path.read_text(encoding="utf-8")
    uapi = uapi_path.read_text(encoding="utf-8")

    callback = extract_function(source, "hwbp_capture_hit")
    require("access_remote_vm" not in callback,
            "exception callback must not read target memory")
    require("copy_from_user" not in callback and "copy_to_user" not in callback,
            "exception callback must not access userspace buffers")
    require("wake_up_interruptible_poll" in callback,
            "exception callback must wake bounded hit waiters")
    require("perf_event_disable_local(event)" in callback and
            callback.index("perf_event_disable_local(event)") <
            callback.index("hwbp_capture_memory"),
            "one-shot event must be disabled before hit-memory capture")
    require("memcpy(hit->registers.regs, regs->regs" in callback and
            "hwbp_capture_memory(slot, record, regs)" in callback,
            "registers and memory must use the same exception pt_regs")

    sample_callback = extract_function(source, "hwbp_sample_hit")
    require("user_mode(regs)" in sample_callback and
            "regs->pc < slot->pc_start" in sample_callback and
            "regs->pc >= slot->pc_end" in sample_callback,
            "software samples must be user-mode and caller-range filtered")
    require("memcpy(sample->registers.regs, regs->regs" in sample_callback and
            "sample->registers.sp = regs->sp" in sample_callback and
            "sample->registers.pc = regs->pc" in sample_callback,
            "software samples must copy the same callback register frame")
    require("copy_from_user" not in sample_callback and
            "access_remote_vm" not in sample_callback and
            "wake_up_interruptible_poll" in sample_callback,
            "software sample callback must stay no-fault and wake readers")

    capture_memory = extract_function(source, "hwbp_capture_memory")
    require("copy_from_user_nofault" in capture_memory,
            "hit-memory capture must use a no-fault current-task copy")
    require("hwbp_capture_user_ptr(address)" in capture_memory,
            "no-fault capture must remove Android userspace pointer tags")
    require("access_remote_vm" not in capture_memory,
            "exception capture must not take the remote-mm read path")
    require("result->status = ret" in capture_memory and
            "result->data_size = 0" in capture_memory and
            "memzero_explicit(capture->capture_data + offset" in capture_memory and
            "offset += descriptor->size" in capture_memory,
            "a failed capture must zero partial bytes, preserve the hit, and advance packing")
    capture_resolve = extract_function(source, "hwbp_capture_resolve_address")
    require("regs->regs[descriptor->reg]" in capture_resolve and
            "regs->sp" in capture_resolve and "regs->pc" in capture_resolve,
            "relative capture must resolve X/SP/PC from the exception registers")
    require("check_add_overflow" in capture_resolve and
            "check_sub_overflow" in capture_resolve and
            "access_ok(hwbp_capture_user_ptr(*address)" in capture_resolve,
            "relative capture address arithmetic must be overflow-checked")
    capture_user_ptr = extract_function(source, "hwbp_capture_user_ptr")
    require("untagged_addr(u64_to_user_ptr(address))" in capture_user_ptr,
            "capture pointers must be canonicalized with the architecture helper")

    batch = extract_function(source, "hwbp_v2_mem_batch_read")
    require("access_remote_vm" in batch, "batch reader is missing remote read")
    require("mutex_lock(&ctx->lock)" not in batch,
            "batch reader must not hold lifecycle mutex across target/user access")
    require("hwbp_session_check_locked" not in batch,
            "batch reader must use short unlocked session checks")
    require(batch.count("hwbp_session_check(ctx, request.session_id)") >= 4,
            "batch reader must check session before allocation, target access, each item, and output")
    require("FOLL_WRITE" not in batch, "unified memory ABI must remain read-only")
    require("request.target_id" in batch and "hwbp_target_check" in batch,
            "batch reader must validate the session-owned target identity")

    target_open = extract_function(source, "hwbp_v2_target_open")
    require("hwbp_get_target_task" in target_open and
            "hwbp_task_starttime" in target_open and
            "target->task = task" in target_open,
            "target open must pin the kernel task and return kernel starttime")
    task_live = extract_function(source, "hwbp_task_is_live")
    require("pid_alive(task)" in task_live and "PF_EXITING" in task_live and
            "task->exit_state" in task_live and "get_task_mm(task)" in task_live,
            "target liveness must reject exiting, zombie, and mm-less tasks")
    target_validate = extract_function(source, "hwbp_target_validate_locked")
    require("hwbp_task_is_live" in target_validate and
            "thread_group_leader" in target_validate and
            "ptrace_may_access" in target_validate,
            "target validation must enforce liveness, leadership, and ptrace policy")
    bp_add = extract_function(source, "hwbp_add_common")
    require("target_id" in bp_add and "same_thread_group" in bp_add,
            "breakpoint add must bind the thread to the kernel target")
    require("hit_record_size = capture_count ? sizeof(struct hwbp_hit_capture)" in bp_add and
            "__GFP_ZERO" in bp_add and "slot->capture_count = capture_count" in bp_add,
            "capture breakpoints must use a zeroed, extended per-slot ring")
    process_mm = extract_function(source, "hwbp_get_process_mm")
    require(process_mm.count("target_id ? -ESTALE") >= 3,
            "bound target reads must map exit and no-mm races to ESTALE")
    process_find = extract_function(source, "hwbp_v2_process_find")
    require("for_each_process" in process_find and
            "thread_group_leader" in process_find and
            "ptrace_may_access" in process_find and
            "hwbp_task_starttime" in process_find,
            "process discovery must return kernel-validated leader identities")
    target_maps = extract_function(source, "hwbp_v2_target_maps")
    require("hwbp_get_discovery_mm" in target_maps and
            "mmap_read_lock" in target_maps and
            "for_each_vma" in target_maps and
            "HWBP_V2_MAP_RESULT_MORE" in target_maps,
            "map discovery must enumerate a pinned target under mmap read lock")

    expiry = extract_function(source, "hwbp_session_expire_locked")
    revoke = extract_function(source, "hwbp_v2_session_revoke")
    release = extract_function(source, "hwbp_release")
    require("hwbp_session_clear_locked(ctx, true," in expiry and
            "HWBP_RELEASE_SESSION_EXPIRE" in expiry,
            "lease expiry must clear session and breakpoints")
    require("hwbp_session_clear_locked(ctx, false," in revoke and
            "HWBP_RELEASE_SESSION_REVOKE" in revoke,
            "session revoke must clear session and breakpoints")
    require("hwbp_session_clear_locked(ctx, false," in release and
            "HWBP_RELEASE_FILE_CLOSE" in release,
            "file release must clear session and breakpoints")
    session_clear = extract_function(source, "hwbp_session_clear_locked")
    require("hwbp_clear_targets_locked(ctx)" in session_clear,
            "session cleanup must release every pinned target")

    destroy_slot = extract_function(source, "hwbp_destroy_slot")
    require("xchg(&slot->event, NULL)" in destroy_slot and
            "unregister_hw_breakpoint(event)" in destroy_slot,
            "slot release must atomically detach and unregister the perf event")
    require("hwbp_release_counts[reason]" in destroy_slot and
            "HWBP_RELEASE_REASON_MAX" in destroy_slot,
            "slot release must account an explicit lifecycle reason")
    require("perf_event_release_kernel(event)" in destroy_slot and
            "HWBP_SLOT_SOFTWARE_SAMPLE" in destroy_slot,
            "software sample events need their native perf release path")
    reaper = extract_function(source, "hwbp_reap_dead_owners_locked")
    require("hwbp_task_is_live(slot->task)" in reaper and
            "HWBP_RELEASE_TARGET_EXIT" in reaper and
            "hwbp_destroy_target(target)" in reaper,
            "maintenance must reap dead breakpoint threads and pinned targets")
    maintenance = extract_function(source, "hwbp_session_expiry_work")
    require("hwbp_reap_dead_owners_locked(ctx)" in maintenance and
            "msecs_to_jiffies(HWBP_REAP_INTERVAL_MS)" in maintenance and
            "#define HWBP_REAP_INTERVAL_MS 250U" in source,
            "dead-owner maintenance must run at the bounded 250 ms interval")

    clear = extract_function(source, "hwbp_v2_bp_clear")
    require("if (!control.breakpoint_id)" in clear and
            "hwbp_destroy_slot(slot, HWBP_RELEASE_EXPLICIT)" in clear,
            "v2 BP_CLEAR must support clear-all and clear-one")

    require("HWBP_V2_MEM_BATCH_MAX           128U" in uapi,
            "batch item bound changed unexpectedly")
    require("HWBP_V2_MEM_ITEM_MAX            256U" in uapi,
            "batch item size changed unexpectedly")
    require("HWBP_V2_FEATURE_READ_ONLY_MEMORY" in uapi,
            "read-only capability marker is missing")
    require("HWBP_V2_FEATURE_TARGET_IDENTITY" in uapi,
            "target identity capability marker is missing")
    require("HWBP_V2_FEATURE_READ_DISCOVERY" in uapi,
            "read discovery capability marker is missing")
    for operation in ("HWBP_V2_TARGET_OPEN", "HWBP_V2_TARGET_VALIDATE",
                      "HWBP_V2_TARGET_CLOSE"):
        require(operation in uapi, f"missing target identity operation: {operation}")
    for operation in ("HWBP_V2_PROCESS_FIND", "HWBP_V2_TARGET_MAPS"):
        require(operation in uapi, f"missing read discovery operation: {operation}")
    require("HWBP_V2_FEATURE_ATOMIC_HIT_MEMORY" in uapi,
            "atomic hit-memory feature marker is missing")
    for operation in ("HWBP_V2_BP_ADD_CAPTURE",
                      "HWBP_V2_BP_GET_CAPTURE_HITS"):
        require(operation in uapi,
                f"missing atomic hit-memory operation: {operation}")
    require("HWBP_V2_CAPTURE_MAX_ITEMS         8U" in uapi and
            "HWBP_V2_CAPTURE_DATA_MAX          512U" in uapi,
            "atomic capture bounds changed unexpectedly")
    sample_add = extract_function(source, "hwbp_v2_sample_add")
    require("PERF_TYPE_SOFTWARE" in sample_add and
            "PERF_COUNT_SW_TASK_CLOCK" in sample_add and
            "perf_event_create_kernel_counter" in sample_add,
            "software sampler must use a task-clock perf software event")
    require("attr.disabled = 1" in sample_add and
            "attr.exclude_kernel = 1" in sample_add and
            "attr.exclude_hv = 1" in sample_add,
            "software sampler must start disabled and exclude privileged modes")
    require("HWBP_V2_FEATURE_SOFTWARE_SAMPLING" in uapi,
            "software sampling feature marker is missing")
    require("HWBP_V2_SAMPLE_PERIOD_MIN_NS" in uapi and
            "HWBP_V2_SAMPLE_PERIOD_MAX_NS" in uapi,
            "software sample period bounds are missing")
    for operation in ("HWBP_V2_SAMPLE_ADD", "HWBP_V2_SAMPLE_ENABLE",
                      "HWBP_V2_SAMPLE_DISABLE", "HWBP_V2_SAMPLE_CLEAR",
                      "HWBP_V2_SAMPLE_GET"):
        require(operation in uapi,
                f"missing software sampling operation: {operation}")
    print("HWBP source invariants: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, UnicodeError) as exc:
        print(f"HWBP source invariants: FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
