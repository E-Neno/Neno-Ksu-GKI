#!/usr/bin/env python3

from __future__ import annotations

import argparse
import errno
import ipaddress
import os
import socket
import ssl
import stat
import struct
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

MAGIC = b"MBR1"
PROTOCOL_VERSION = 1
HEADER = struct.Struct("!4sHHIIi")
DEFAULT_PORT = 27183
DEFAULT_TIMEOUT = 30.0
TOKEN_SIZE = 32
MAX_BATCH = 128
MAX_READ_SIZE = 256
MAX_PAYLOAD = 64 * 1024
ALPN_PROTOCOL = "membridge/1"

CMD_AUTH = 1
CMD_PING = 2
CMD_INFO = 3
CMD_BATCH_READ = 4


class MemBridgeError(RuntimeError):
    pass


class MemBridgeRemoteError(MemBridgeError):
    def __init__(self, status: int) -> None:
        error_name = errno.errorcode.get(-status, "UNKNOWN") if status < 0 else "UNKNOWN"
        super().__init__(f"daemon returned {status} ({error_name})")
        self.status = status


@dataclass(frozen=True)
class BridgeInfo:
    daemon_version: int
    protocol_version: int
    capabilities: int
    max_batch: int
    max_read_size: int
    port: int


@dataclass(frozen=True)
class ReadResult:
    address: int
    requested_size: int
    status: int
    data: bytes


def create_tls_context(
    ca_path: Path,
    cert_path: Path,
    key_path: Path,
) -> ssl.SSLContext:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.verify_mode = ssl.CERT_REQUIRED
    context.check_hostname = True
    context.keylog_filename = None
    context.load_verify_locations(cafile=str(ca_path))
    context.load_cert_chain(certfile=str(cert_path), keyfile=str(key_path))
    context.set_alpn_protocols([ALPN_PROTOCOL])
    return context


class MemBridgeClient:
    def __init__(
        self,
        host: str,
        token: bytes,
        *,
        port: int = DEFAULT_PORT,
        timeout: float = DEFAULT_TIMEOUT,
        tls_context: ssl.SSLContext | None = None,
        server_name: str | None = None,
        allow_plaintext_loopback: bool = False,
    ) -> None:
        if len(token) != TOKEN_SIZE:
            raise ValueError(f"token must contain exactly {TOKEN_SIZE} bytes")
        if (tls_context is None) != (server_name is None):
            raise ValueError("tls_context and server_name must be provided together")
        if tls_context is None:
            if not allow_plaintext_loopback:
                raise ValueError("plaintext loopback requires explicit opt-in")
            try:
                plaintext_ip = ipaddress.ip_address(host)
            except ValueError as exc:
                raise ValueError(
                    "plaintext host must be a numeric loopback address"
                ) from exc
            if not plaintext_ip.is_loopback:
                raise ValueError("plaintext connections are restricted to loopback")
        self._host = host
        self._port = port
        self._timeout = timeout
        self._token = bytes(token)
        self._tls_context = tls_context
        self._server_name = server_name
        self._socket: socket.socket | None = None
        self._next_request_id = 1
        self._request_lock = threading.RLock()

    def __enter__(self) -> MemBridgeClient:
        self.connect()
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.close()

    def connect(self) -> None:
        with self._request_lock:
            if self._socket is not None:
                return
            raw_sock = socket.create_connection(
                (self._host, self._port), self._timeout
            )
            sock = raw_sock
            try:
                raw_sock.settimeout(self._timeout)
                raw_sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                if self._tls_context is not None:
                    sock = self._tls_context.wrap_socket(
                        raw_sock,
                        server_hostname=self._server_name,
                    )
                    if sock.selected_alpn_protocol() != ALPN_PROTOCOL:
                        raise ssl.SSLError(
                            f"server did not negotiate ALPN {ALPN_PROTOCOL!r}"
                        )
                self._socket = sock
                self._request(CMD_AUTH, self._token)
            except BaseException:
                sock.close()
                self._socket = None
                raise

    def close(self) -> None:
        with self._request_lock:
            if self._socket is not None:
                self._socket.close()
                self._socket = None

    def _recv_exact(self, size: int) -> bytes:
        if self._socket is None:
            raise MemBridgeError("client is not connected")
        data = bytearray(size)
        view = memoryview(data)
        received = 0
        while received < size:
            count = self._socket.recv_into(view[received:])
            if not count:
                raise ConnectionError("daemon closed the connection")
            received += count
        return bytes(data)

    def _request(self, command: int, payload: bytes = b"") -> bytes:
        if len(payload) > MAX_PAYLOAD:
            raise ValueError("payload exceeds 64 KiB")
        with self._request_lock:
            if self._socket is None:
                raise MemBridgeError("client is not connected")
            try:
                request_id = self._next_request_id
                self._next_request_id = (request_id + 1) & 0xFFFFFFFF or 1
                header = HEADER.pack(
                    MAGIC,
                    PROTOCOL_VERSION,
                    command,
                    request_id,
                    len(payload),
                    0,
                )
                self._socket.sendall(header + payload)

                raw_header = self._recv_exact(HEADER.size)
                magic, version, response_command, response_id, size, status = (
                    HEADER.unpack(raw_header)
                )
                if magic != MAGIC or version != PROTOCOL_VERSION:
                    raise MemBridgeError("invalid response header")
                if response_command != command or response_id != request_id:
                    raise MemBridgeError("response does not match request")
                if size > MAX_PAYLOAD:
                    raise MemBridgeError("response payload exceeds 64 KiB")
                response = self._recv_exact(size) if size else b""
                if status:
                    raise MemBridgeRemoteError(status)
                return response
            except MemBridgeRemoteError:
                raise
            except (OSError, ConnectionError, MemBridgeError):
                self.close()
                raise

    def ping(self) -> float:
        payload = struct.pack("!Q", time.monotonic_ns())
        started = time.perf_counter_ns()
        response = self._request(CMD_PING, payload)
        elapsed_ms = (time.perf_counter_ns() - started) / 1_000_000
        if response != payload:
            self._protocol_error("ping payload mismatch")
        return elapsed_ms

    def info(self) -> BridgeInfo:
        payload = self._request(CMD_INFO)
        if len(payload) != 16:
            self._protocol_error(f"invalid info response size: {len(payload)}")
        daemon_version, protocol_version, capabilities, max_batch, max_size, port, reserved = (
            struct.unpack("!HHIHHHH", payload)
        )
        if reserved:
            self._protocol_error("invalid info response")
        return BridgeInfo(
            daemon_version=daemon_version,
            protocol_version=protocol_version,
            capabilities=capabilities,
            max_batch=max_batch,
            max_read_size=max_size,
            port=port,
        )

    def batch_read(
        self, pid: int, requests: Iterable[tuple[int, int]]
    ) -> list[ReadResult]:
        items = list(requests)
        if not 1 <= pid <= 0x7FFFFFFF:
            raise ValueError("pid must be between 1 and INT32_MAX")
        if not 1 <= len(items) <= MAX_BATCH:
            raise ValueError(f"request count must be 1..{MAX_BATCH}")

        payload = bytearray(struct.pack("!IHH", pid, len(items), 0))
        for address, size in items:
            if not 0 <= address <= 0xFFFFFFFFFFFFFFFF:
                raise ValueError(f"invalid address: {address}")
            if not 1 <= size <= MAX_READ_SIZE:
                raise ValueError(f"size for 0x{address:x} must be 1..{MAX_READ_SIZE}")
            payload.extend(struct.pack("!QHH", address, size, 0))

        response = self._request(CMD_BATCH_READ, bytes(payload))
        if len(response) < 4:
            self._protocol_error("truncated batch response")
        count, reserved = struct.unpack_from("!HH", response)
        if count != len(items) or reserved:
            self._protocol_error("batch response count mismatch")

        results: list[ReadResult] = []
        offset = 4
        for address, requested_size in items:
            if offset + 8 > len(response):
                self._protocol_error("truncated batch item header")
            status, data_size, item_reserved = struct.unpack_from(
                "!iHH", response, offset
            )
            offset += 8
            if item_reserved or data_size > requested_size or data_size > MAX_READ_SIZE:
                self._protocol_error("invalid batch item header")
            if status < 0 and data_size:
                self._protocol_error("failed batch item contains data")
            if status >= 0 and status != data_size:
                self._protocol_error("batch item status and data size differ")
            end = offset + data_size
            if end > len(response):
                self._protocol_error("truncated batch item data")
            results.append(
                ReadResult(address, requested_size, status, response[offset:end])
            )
            offset = end
        if offset != len(response):
            self._protocol_error("batch response has trailing data")
        return results

    def _protocol_error(self, message: str) -> None:
        self.close()
        raise MemBridgeError(message)


def load_requests(path: Path | None) -> list[tuple[int, int]]:
    stream = path.open("r", encoding="utf-8") if path else sys.stdin
    requests: list[tuple[int, int]] = []
    try:
        for line_number, raw_line in enumerate(stream, 1):
            line = raw_line.split("#", 1)[0].strip()
            if not line:
                continue
            fields = line.split()
            if len(fields) != 2:
                raise ValueError(f"invalid input at line {line_number}: {line!r}")
            requests.append((int(fields[0], 16), int(fields[1], 0)))
    finally:
        if path:
            stream.close()
    return requests


def load_token(path: Path) -> bytes:
    with _open_token_file(path) as stream:
        metadata = os.fstat(stream.fileno())
        if not stat.S_ISREG(metadata.st_mode):
            raise ValueError("token file must be a regular file")
        if metadata.st_size != TOKEN_SIZE:
            raise ValueError(f"token file must contain exactly {TOKEN_SIZE} bytes")
        token = stream.read(TOKEN_SIZE + 1)
    if len(token) != TOKEN_SIZE:
        raise ValueError(f"token file must contain exactly {TOKEN_SIZE} bytes")
    return token


def _open_token_file(path: Path):
    if os.name != "nt":
        flags = os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW
        descriptor = os.open(path, flags)
        return os.fdopen(descriptor, "rb", closefd=True)

    import ctypes
    import msvcrt
    from ctypes import wintypes

    generic_read = 0x80000000
    file_share_read = 0x00000001
    open_existing = 3
    file_flag_open_reparse_point = 0x00200000
    file_attribute_normal = 0x00000080
    file_attribute_reparse_point = 0x00000400
    file_attribute_tag_info = 9
    invalid_handle_value = ctypes.c_void_p(-1).value

    class FileAttributeTagInfo(ctypes.Structure):
        _fields_ = [
            ("FileAttributes", wintypes.DWORD),
            ("ReparseTag", wintypes.DWORD),
        ]

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    create_file = kernel32.CreateFileW
    create_file.argtypes = [
        wintypes.LPCWSTR,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.LPVOID,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.HANDLE,
    ]
    create_file.restype = wintypes.HANDLE
    get_file_information = kernel32.GetFileInformationByHandleEx
    get_file_information.argtypes = [
        wintypes.HANDLE,
        ctypes.c_int,
        wintypes.LPVOID,
        wintypes.DWORD,
    ]
    get_file_information.restype = wintypes.BOOL
    close_handle = kernel32.CloseHandle
    close_handle.argtypes = [wintypes.HANDLE]
    close_handle.restype = wintypes.BOOL
    handle = create_file(
        os.path.abspath(path),
        generic_read,
        file_share_read,
        None,
        open_existing,
        file_attribute_normal | file_flag_open_reparse_point,
        None,
    )
    if handle == invalid_handle_value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        information = FileAttributeTagInfo()
        if not get_file_information(
            handle,
            file_attribute_tag_info,
            ctypes.byref(information),
            ctypes.sizeof(information),
        ):
            raise ctypes.WinError(ctypes.get_last_error())
        if information.FileAttributes & file_attribute_reparse_point:
            raise ValueError("token file must not be a reparse point")
        descriptor = msvcrt.open_osfhandle(
            int(handle), os.O_RDONLY | os.O_BINARY
        )
        handle = invalid_handle_value
        return os.fdopen(descriptor, "rb", closefd=True)
    finally:
        if handle != invalid_handle_value:
            close_handle(handle)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Local membridge test client")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT)
    parser.add_argument("--token-file", type=Path, required=True)
    parser.add_argument("--tls-ca", type=Path)
    parser.add_argument("--tls-cert", type=Path)
    parser.add_argument("--tls-key", type=Path)
    parser.add_argument("--server-name")
    parser.add_argument("--allow-plaintext-loopback", action="store_true")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("ping")
    commands.add_parser("info")
    read_parser = commands.add_parser("read")
    read_parser.add_argument("pid", type=int)
    read_parser.add_argument("file", type=Path, nargs="?")
    args = parser.parse_args(argv)

    tls_values = (args.tls_ca, args.tls_cert, args.tls_key, args.server_name)
    if any(value is not None for value in tls_values) and not all(
        value is not None for value in tls_values
    ):
        parser.error(
            "--tls-ca, --tls-cert, --tls-key, and --server-name "
            "must be provided together"
        )
    if (
        not any(value is not None for value in tls_values)
        and not args.allow_plaintext_loopback
    ):
        parser.error("TLS is required unless --allow-plaintext-loopback is set")
    if all(value is not None for value in tls_values) and args.allow_plaintext_loopback:
        parser.error("--allow-plaintext-loopback cannot be combined with TLS")
    return args


def main() -> int:
    args = parse_args()

    try:
        token = load_token(args.token_file)
        tls_context = None
        if args.tls_ca is not None:
            tls_context = create_tls_context(
                args.tls_ca,
                args.tls_cert,
                args.tls_key,
            )
        with MemBridgeClient(
            args.host,
            token,
            port=args.port,
            timeout=args.timeout,
            tls_context=tls_context,
            server_name=args.server_name,
            allow_plaintext_loopback=args.allow_plaintext_loopback,
        ) as client:
            if args.command == "ping":
                print(f"{client.ping():.3f} ms")
            elif args.command == "info":
                info = client.info()
                print(
                    f"daemon={info.daemon_version} protocol={info.protocol_version} "
                    f"capabilities=0x{info.capabilities:x} "
                    f"max_batch={info.max_batch} max_read={info.max_read_size} "
                    f"port={info.port}"
                )
            else:
                failed = False
                for result in client.batch_read(args.pid, load_requests(args.file)):
                    if result.status < 0:
                        print(f"0x{result.address:x} ERROR({result.status})")
                        failed = True
                    else:
                        print(f"0x{result.address:x} {result.data.hex()}")
                if failed:
                    return 1
    except (OSError, ValueError, MemBridgeError) as exc:
        print(exc, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
