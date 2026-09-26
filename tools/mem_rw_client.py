#!/usr/bin/env python3

from __future__ import annotations

import argparse
import socket
import sys
from pathlib import Path
from typing import Iterable

DEFAULT_PORT = 13338
DEFAULT_TIMEOUT = 30.0
MAX_REQUEST_BYTES = 64 * 1024
MAX_REQUESTS = 128
MAX_READ_SIZE = 256


class BatchReadError(RuntimeError):
    def __init__(self, failed: list[int], partial: dict[int, bytes]) -> None:
        addresses = ", ".join(f"0x{addr:x}" for addr in failed)
        super().__init__(f"memory read failed for: {addresses}")
        self.failed = failed
        self.partial = partial


def batch_read(
    host: str,
    pid: int,
    requests: Iterable[tuple[int, int]],
    *,
    port: int = DEFAULT_PORT,
    timeout: float = DEFAULT_TIMEOUT,
) -> dict[int, bytes]:
    items = list(requests)
    if pid <= 0:
        raise ValueError("pid must be positive")
    if not items or len(items) > MAX_REQUESTS:
        raise ValueError(f"request count must be between 1 and {MAX_REQUESTS}")

    expected: dict[int, int] = {}
    lines = [str(pid)]
    for addr, size in items:
        if addr < 0 or addr > 0xFFFFFFFFFFFFFFFF:
            raise ValueError(f"invalid address: {addr}")
        if not 1 <= size <= MAX_READ_SIZE:
            raise ValueError(f"size for 0x{addr:x} must be 1..{MAX_READ_SIZE}")
        if addr in expected:
            raise ValueError(f"duplicate address: 0x{addr:x}")
        expected[addr] = size
        lines.append(f"{addr:x} {size}")

    payload = ("\n".join(lines) + "\n\n").encode("ascii")
    if len(payload) > MAX_REQUEST_BYTES:
        raise ValueError("encoded request exceeds 64 KiB")

    results: dict[int, bytes] = {}
    failed: list[int] = []
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        sock.sendall(payload)
        with sock.makefile("rb") as response:
            while True:
                raw_line = response.readline(2048)
                if not raw_line:
                    raise ConnectionError("daemon closed before response terminator")
                line = raw_line.strip()
                if not line:
                    break
                if line == b"ERROR":
                    raise RuntimeError("daemon rejected the request")

                parts = line.split(None, 1)
                if len(parts) != 2:
                    raise RuntimeError(f"invalid daemon response: {line!r}")
                addr = int(parts[0], 16)
                if addr not in expected or addr in results or addr in failed:
                    raise RuntimeError(f"unexpected response address: 0x{addr:x}")
                if parts[1] == b"ERROR":
                    failed.append(addr)
                    continue

                data = bytes.fromhex(parts[1].decode("ascii"))
                if len(data) != expected[addr]:
                    raise RuntimeError(
                        f"short response for 0x{addr:x}: "
                        f"{len(data)}/{expected[addr]} bytes"
                    )
                results[addr] = data

    if len(results) + len(failed) != len(items):
        raise RuntimeError("daemon response count does not match request count")
    if failed:
        raise BatchReadError(failed, results)
    return results


def _load_requests(path: Path | None) -> list[tuple[int, int]]:
    stream = path.open("r", encoding="utf-8") if path else sys.stdin
    requests: list[tuple[int, int]] = []
    try:
        for line_no, line in enumerate(stream, 1):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            fields = line.split()
            if len(fields) != 2:
                raise ValueError(f"invalid input at line {line_no}: {line!r}")
            requests.append((int(fields[0], 16), int(fields[1], 0)))
    finally:
        if path:
            stream.close()
    return requests


def main() -> int:
    parser = argparse.ArgumentParser(description="Batch-read Android process memory")
    parser.add_argument("host")
    parser.add_argument("pid", type=int)
    parser.add_argument("file", type=Path, nargs="?")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT)
    args = parser.parse_args()

    try:
        results = batch_read(
            args.host,
            args.pid,
            _load_requests(args.file),
            port=args.port,
            timeout=args.timeout,
        )
    except (OSError, ValueError, RuntimeError) as exc:
        print(exc, file=sys.stderr)
        return 1

    for addr, data in results.items():
        print(f"0x{addr:x} {data.hex()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
