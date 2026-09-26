#!/usr/bin/env python3
"""Validate the bounded perf HWBP owner ledger invariants."""

from __future__ import annotations

import pathlib
import sys


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def function_body(source: str, name: str) -> str:
    marker = f"{name}("
    start = source.find(marker)
    require(start >= 0, f"missing function: {name}")
    brace = source.find("{", start)
    require(brace >= 0, f"missing body: {name}")
    depth = 0
    for index in range(brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[brace : index + 1]
    raise AssertionError(f"unterminated function: {name}")


def main() -> int:
    path = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(
        __file__
    ).with_name("hw_breakpoint.c")
    source = path.read_text(encoding="utf-8")

    require("#define HWBP_OWNER_ACTIVE_MAX\t256" in source,
            "active owner ledger bound changed unexpectedly")
    require("#define HWBP_OWNER_HISTORY_MAX\t512" in source,
            "owner history bound changed unexpectedly")
    reserve = function_body(source, "hwbp_owner_record_reserve")
    release = function_body(source, "hwbp_owner_record_release")
    fill = function_body(source, "hwbp_owner_fill_record")
    identity = function_body(source, "hwbp_owner_fill_identity")
    reserve_slot = function_body(source, "__reserve_bp_slot")
    release_slot = function_body(source, "__release_bp_slot")

    require("hwbp_owner_record_reserve" in reserve_slot and
            "goto out" in reserve_slot,
            "every reserve result must enter the owner ledger")
    require("hwbp_owner_record_release" in release_slot and
            "WARN_ON(ret)" in release_slot,
            "every release result must enter the owner ledger")
    require("raw_spin_lock_irqsave" in reserve and
            "raw_spin_unlock_irqrestore" in reserve and
            "raw_spin_lock_irqsave" in release and
            "raw_spin_unlock_irqrestore" in release,
            "owner updates must be serialized by an IRQ-safe fixed lock")
    require("hwbp_owner_stats.reserve_failures++" in reserve and
            "hwbp_owner_stats.reserve_successes++" in reserve and
            "hwbp_owner_stats.release_failures++" in release and
            "hwbp_owner_stats.release_successes++" in release,
            "owner reserve/release counters are incomplete")
    require("hwbp_owner_stats.unmatched_releases++" in release and
            "hwbp_owner_stats.ledger_overflows++" in reserve,
            "unmatched release and bounded-ledger overflow counters are missing")
    require("hwbp_owner_fill_record" not in release and
            "event_key" in release and
            "hwbp_owner_fill_identity(&record.actor, current)" in release and
            "(unsigned long)bp" in release_slot,
            "release accounting must use the cached ledger, not perf event fields")
    require("current" in fill and "bp->hw.target" in fill and
            "bp->overflow_handler" in fill and
            "task->start_boottime" in identity and
            "get_task_comm" in identity,
            "records must identify creator, handler, target, and start context")
    require("hwbp_owner_task(bp)" in fill and
            "IS_ERR_OR_NULL(task)" in source and
            "READ_ONCE(bp->owner)" not in fill,
            "kernel-owned perf owner sentinels must not be dereferenced")
    require("kvzalloc" not in reserve and "kzalloc" not in reserve and
            "kmalloc" not in reserve and "kvzalloc" not in release and
            "kzalloc" not in release and "kmalloc" not in release,
            "reserve/release hot paths must not allocate")
    require("debugfs_create_file(\"hw_breakpoint_owners\", 0400" in source and
            "HISTORY_BEGIN" in source and "ACTIVE_BEGIN" in source,
            "root-only debugfs snapshot is missing")
    require("HWBP_OWNER_RESERVE_FAIL" in source and
            "HWBP_OWNER_RELEASE_FAIL" in source,
            "failed lifecycle operations must be represented explicitly")
    print("HWBP owner accounting invariants: PASS")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, UnicodeError) as exc:
        print(f"HWBP owner accounting invariants: FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
