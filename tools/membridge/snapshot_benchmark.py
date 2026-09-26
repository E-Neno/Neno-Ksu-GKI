"""Daemon-only snapshot stream benchmark.

This script never flashes or reboots a device. It reports device timestamps,
Host receive cadence, segmented timings, ring depth, drops, and optional RSS.
"""

from __future__ import annotations

import argparse
import json
import os
import time
from pathlib import Path

from membridge_client import (
    MemBridgeClient,
    SNAPSHOT_FLAG_DROPPED,
    SNAPSHOT_FLAG_OVERRUN,
    SNAPSHOT_FLAG_STOPPED,
    create_tls_context,
    create_tls_context_pem,
    load_credential_store,
    load_token,
)


def percentile(values: list[float], p: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    index = min(len(ordered) - 1, int((len(ordered) - 1) * p))
    return ordered[index]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True)
    parser.add_argument("--source-address")
    parser.add_argument("--port", type=int, default=27443)
    parser.add_argument("--pid", type=int, required=True)
    credentials = parser.add_mutually_exclusive_group(required=True)
    credentials.add_argument("--credential-store", type=Path)
    credentials.add_argument("--token-file", type=Path)
    parser.add_argument("--tls-ca", type=Path)
    parser.add_argument("--tls-cert", type=Path)
    parser.add_argument("--tls-key", type=Path)
    parser.add_argument("--server-name")
    parser.add_argument("--duration", type=float, default=60.0)
    parser.add_argument(
        "--descriptor", action="append", required=True, metavar="ADDR:SIZE",
        help="repeat up to 128 times; duplicates are intentionally preserved",
    )
    args = parser.parse_args()
    descriptors: list[tuple[int, int]] = []
    for raw in args.descriptor:
        address, size = raw.rsplit(":", 1)
        descriptors.append((int(address, 0), int(size, 0)))
    if not 1 <= len(descriptors) <= 128:
        parser.error("descriptor count must be 1..128")

    if args.credential_store is not None:
        credentials = load_credential_store(args.credential_store)
        token = credentials.token
        server_name = credentials.server_name
        tls = create_tls_context_pem(credentials, protocol_version=2)
    else:
        if not all((args.tls_ca, args.tls_cert, args.tls_key, args.server_name)):
            parser.error("--tls-ca, --tls-cert, --tls-key, and --server-name are required with --token-file")
        token = load_token(args.token_file)
        server_name = args.server_name
        tls = create_tls_context(
            args.tls_ca, args.tls_cert, args.tls_key, protocol_version=2
        )
    samples = 0
    host_intervals: list[float] = []
    device_intervals: list[float] = []
    ioctl_us: list[float] = []
    encode_us: list[float] = []
    send_us: list[float] = []
    reported_sample_intervals: list[float] = []
    max_depth = 0
    dropped = 0
    dropped_flag_samples = 0
    overrun_flag_samples = 0
    stopped_flag_samples = 0
    started_host = None
    rss_before = None
    try:
        import psutil  # type: ignore
        rss_before = psutil.Process(os.getpid()).memory_info().rss
    except ImportError:
        pass

    with MemBridgeClient(
        args.host,
        token,
        port=args.port,
        timeout=2.0,
        tls_context=tls,
        server_name=server_name,
        protocol_version=2,
        source_address=args.source_address,
    ) as client:
        with client.target(args.pid) as target:
            with client.snapshot_subscribe(target.handle, descriptors) as stream:
                started_host = time.monotonic()
                deadline = time.monotonic() + args.duration
                previous_host = None
                previous_device = None
                while time.monotonic() < deadline:
                    sample = stream.read(wait_ms=1000)
                    now = time.monotonic_ns()
                    samples += 1
                    if previous_host is not None:
                        host_intervals.append((now - previous_host) / 1000.0)
                    if previous_device is not None:
                        device_intervals.append(
                            (sample.timestamp_ns - previous_device) / 1000.0
                        )
                    previous_host = now
                    previous_device = sample.timestamp_ns
                    ioctl_us.append(sample.ioctl_us)
                    encode_us.append(sample.encode_us)
                    send_us.append(sample.send_us)
                    reported_sample_intervals.append(sample.sample_interval_us)
                    max_depth = max(max_depth, sample.queue_depth)
                    dropped = max(dropped, sample.dropped)
                    dropped_flag_samples += bool(sample.flags & SNAPSHOT_FLAG_DROPPED)
                    overrun_flag_samples += bool(sample.flags & SNAPSHOT_FLAG_OVERRUN)
                    stopped_flag_samples += bool(sample.flags & SNAPSHOT_FLAG_STOPPED)
    elapsed = max(0.001, time.monotonic() - (started_host or time.monotonic()))
    rss_after = None
    try:
        import psutil  # type: ignore
        rss_after = psutil.Process(os.getpid()).memory_info().rss
    except ImportError:
        pass
    report = {
        "duration_s": elapsed,
        "descriptor_count": len(descriptors),
        "samples": samples,
        "device_rate_hz": samples / elapsed,
        "host_rate_hz": samples / elapsed,
        "device_sample_interval_p95_us": percentile(device_intervals, 0.95),
        "host_receive_interval_p95_us": percentile(host_intervals, 0.95),
        "ioctl_us_p95": percentile(ioctl_us, 0.95),
        "encode_us_p95": percentile(encode_us, 0.95),
        "send_us_p95": percentile(send_us, 0.95),
        "reported_sample_interval_p95_us": percentile(
            reported_sample_intervals, 0.95
        ),
        "queue_depth_max": max_depth,
        "dropped_overrun": dropped,
        "dropped_count_max": dropped,
        "dropped_flag_samples": dropped_flag_samples,
        "overrun_flag_samples": overrun_flag_samples,
        "stopped_flag_samples": stopped_flag_samples,
        "host_rss_before": rss_before,
        "host_rss_after": rss_after,
        "host_rss_delta": (rss_after - rss_before)
        if rss_before is not None and rss_after is not None else None,
    }
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
