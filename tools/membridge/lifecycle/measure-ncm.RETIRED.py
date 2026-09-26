#!/usr/bin/env python3
from __future__ import annotations

import argparse
import math
import statistics
import sys
import time
from pathlib import Path

MEMBRIDGE_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MEMBRIDGE_ROOT))

from membridge_client import (  # noqa: E402
    MemBridgeClient,
    create_tls_context_pem,
    load_credential_store,
)


def parse_int(value: str) -> int:
    return int(value, 0)


def percentile(values: list[float], fraction: float) -> float:
    ordered = sorted(values)
    index = max(0, math.ceil(len(ordered) * fraction) - 1)
    return ordered[index]


def format_summary(name: str, values: list[float]) -> str:
    return (
        f"{name} count={len(values)} min={min(values):.3f} "
        f"p50={percentile(values, 0.50):.3f} "
        f"p95={percentile(values, 0.95):.3f} "
        f"p99={percentile(values, 0.99):.3f} "
        f"max={max(values):.3f} mean={statistics.fmean(values):.3f} ms"
    )


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Low-memory MemBridge NCM latency measurement"
    )
    parser.add_argument("--credential-store", type=Path, required=True)
    parser.add_argument("--host", default="192.168.42.1")
    parser.add_argument("--port", type=int, default=27443)
    parser.add_argument("--pid", type=int, required=True)
    parser.add_argument("--base", type=parse_int, required=True)
    parser.add_argument("--warmup", type=int, default=10)
    parser.add_argument("--ping-samples", type=int, default=200)
    parser.add_argument("--batch-samples", type=int, default=100)
    parser.add_argument("--batch-count", type=int, default=128)
    args = parser.parse_args()
    if not 0 <= args.warmup <= 1000:
        parser.error("--warmup must be between 0 and 1000")
    if not 1 <= args.ping_samples <= 10000:
        parser.error("--ping-samples must be between 1 and 10000")
    if not 1 <= args.batch_samples <= 10000:
        parser.error("--batch-samples must be between 1 and 10000")
    if not 1 <= args.batch_count <= 128:
        parser.error("--batch-count must be between 1 and 128")
    if args.base <= 0:
        parser.error("--base must be positive")
    return args


def main() -> int:
    args = parse_args()
    credentials = load_credential_store(args.credential_store)
    tls_context = create_tls_context_pem(credentials)
    requests = [(args.base + index * 4, 4) for index in range(args.batch_count)]

    with MemBridgeClient(
        args.host,
        credentials.token,
        port=args.port,
        timeout=5.0,
        tls_context=tls_context,
        server_name=credentials.server_name,
    ) as client:
        info = client.info()
        if info.max_batch < args.batch_count or info.max_read_size < 4:
            raise RuntimeError("server limits are below the requested benchmark shape")
        for _ in range(args.warmup):
            client.ping()

        ping_samples = [client.ping() for _ in range(args.ping_samples)]
        batch_samples: list[float] = []
        for _ in range(args.batch_samples):
            started = time.perf_counter_ns()
            results = client.batch_read(args.pid, requests)
            elapsed_ms = (time.perf_counter_ns() - started) / 1_000_000
            failures = [
                (index, result.address, result.status)
                for index, result in enumerate(results)
                if result.status != 4 or len(result.data) != 4
            ]
            if len(results) != args.batch_count or failures:
                detail = ", ".join(
                    f"index={index} address=0x{address:x} status={status}"
                    for index, address, status in failures[:8]
                )
                raise RuntimeError(
                    f"batch read returned {len(results)}/{args.batch_count} items; "
                    f"failures={len(failures)} {detail}"
                )
            if results[0].data != b"\x7fELF":
                raise RuntimeError(
                    f"first batch item is not ELF magic: {results[0].data.hex()}"
                )
            batch_samples.append(elapsed_ms)

    print(format_summary("PING", ping_samples))
    print(format_summary(f"BATCH_READ[{args.batch_count}]", batch_samples))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
