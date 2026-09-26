#!/usr/bin/env python3

from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

from membridge_client import (
    CAP_HWBP_HIT_MEMORY,
    PROCESS_NAME_SIZE,
    BreakpointType,
    HwbpMemoryCapture,
    MemBridgeClient,
    create_tls_context_pem,
    load_credential_store,
)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run the MemBridge atomic HWBP hit-memory acceptance loop."
    )
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=27443)
    parser.add_argument("--credential-store", type=Path, required=True)
    parser.add_argument("--target-name", default="membridge_worke")
    parser.add_argument("--binary-name", default="membridge_worker")
    parser.add_argument("--symbol-offset", type=lambda value: int(value, 0), required=True)
    parser.add_argument("--iterations", type=int, default=100)
    parser.add_argument("--timeout", type=float, default=10.0)
    return parser.parse_args()


def name_payload(name: str) -> bytes:
    encoded = name.encode("utf-8")
    if not 1 <= len(encoded) < PROCESS_NAME_SIZE:
        raise ValueError("trigger name must encode to 1..15 bytes")
    return encoded + bytes(PROCESS_NAME_SIZE - len(encoded))


def find_load_bias(target, binary_name: str) -> tuple[int, tuple]:
    after = 0
    mappings = []
    while True:
        page = target.maps(after_start=after, capacity=128)
        mappings.extend(page.mappings)
        if not page.more:
            break
        after = page.next_after_start
    bases = [item.start for item in mappings if item.name == binary_name and item.file_offset == 0]
    if len(bases) != 1:
        raise RuntimeError(f"expected one load-bias mapping for {binary_name}, got {bases}")
    return bases[0], tuple(mappings)


def main() -> int:
    args = parse_args()
    if args.iterations < 1:
        raise ValueError("iterations must be positive")
    credentials = load_credential_store(args.credential_store)
    tls_context = create_tls_context_pem(credentials, protocol_version=2)
    started = time.monotonic()
    previous_sequence = 0
    previous_timestamp = 0
    breakpoint = 0

    with MemBridgeClient(
        args.host,
        credentials.token,
        port=args.port,
        timeout=args.timeout,
        tls_context=tls_context,
        server_name=credentials.server_name,
        protocol_version=2,
    ) as client:
        info = client.info()
        if not info.capabilities & CAP_HWBP_HIT_MEMORY:
            raise RuntimeError("daemon does not advertise atomic HWBP hit memory")
        identities = client.find_processes(args.target_name)
        if len(identities) != 1:
            raise RuntimeError(
                f"expected one {args.target_name!r} process, got {len(identities)}"
            )
        identity = identities[0]
        with client.target(
            identity.pid, expected_starttime=identity.starttime
        ) as target:
            load_bias, mappings = find_load_bias(target, args.binary_name)
            address = load_bias + args.symbol_offset
            executable = any(
                item.name == args.binary_name
                and item.start <= address < item.end
                and item.flags & 0x4
                for item in mappings
            )
            if not executable or address & 3:
                raise RuntimeError(
                    f"symbol address is not aligned executable memory: 0x{address:x}"
                )
            breakpoint = target.add_breakpoint(
                identity.pid,
                address,
                BreakpointType.EXECUTE,
                4,
                captures=(
                    HwbpMemoryCapture.register("x0", 0, 16),
                    HwbpMemoryCapture.register("x2", 0, 16),
                    HwbpMemoryCapture.register("x4", 0, 16),
                ),
            )
            try:
                for iteration in range(args.iterations):
                    trigger_name = (
                        "capture_even" if iteration % 2 == 0 else "capture_odd"
                    )
                    expected_payload = name_payload(trigger_name)
                    client.enable_breakpoint(breakpoint)
                    client.find_processes(trigger_name)
                    batch = client.get_hits(
                        breakpoint,
                        after_sequence=previous_sequence,
                        capacity=1,
                        wait_ms=1000,
                    )
                    if batch.dropped or len(batch.hits) != 1:
                        raise RuntimeError(
                            f"lost hit at iteration {iteration + 1}: "
                            f"count={len(batch.hits)} dropped={batch.dropped}"
                        )
                    hit = batch.hits[0]
                    if hit.sequence != previous_sequence + 1:
                        raise RuntimeError(
                            f"non-contiguous sequence {hit.sequence} after "
                            f"{previous_sequence}"
                        )
                    if hit.timestamp_ns <= previous_timestamp or hit.pc != address:
                        raise RuntimeError(
                            "non-monotonic timestamp or unexpected hit PC"
                        )
                    if len(hit.captures) != 3:
                        raise RuntimeError("capture result count mismatch")
                    for capture_index, register_index in enumerate((0, 2, 4)):
                        result = hit.captures[capture_index]
                        if (
                            result.address != hit.registers[register_index]
                            or result.status != result.requested_size
                            or result.data_size != result.requested_size
                            or len(result.data) != result.requested_size
                        ):
                            raise RuntimeError(
                                "register/capture mismatch "
                                f"iteration={iteration + 1} item={capture_index} "
                                f"register=0x{hit.registers[register_index]:x} "
                                f"address=0x{result.address:x} "
                                f"requested={result.requested_size} "
                                f"status={result.status} "
                                f"data_size={result.data_size} "
                                f"data={result.data.hex()}"
                            )
                    if hit.captures[1].data != expected_payload:
                        raise RuntimeError(
                            f"stale request capture at iteration {iteration + 1}: "
                            f"expected={expected_payload.hex()} "
                            f"actual={hit.captures[1].data.hex()}"
                        )
                    previous_sequence = hit.sequence
                    previous_timestamp = hit.timestamp_ns
            finally:
                if breakpoint:
                    client.clear_breakpoints(breakpoint)
                    breakpoint = 0
        client.reset_session()

    elapsed = time.monotonic() - started
    print(
        json.dumps(
            {
                "iterations": args.iterations,
                "last_sequence": previous_sequence,
                "elapsed_seconds": round(elapsed, 6),
                "hits_per_second": round(args.iterations / elapsed, 3),
                "dropped": 0,
            },
            sort_keys=True,
        )
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
