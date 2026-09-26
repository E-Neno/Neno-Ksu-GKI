#!/usr/bin/env python3

from __future__ import annotations

import argparse
import base64
import ctypes
import errno
import enum
import ipaddress
import json
import os
import re
import socket
import ssl
import stat
import struct
import sys
import tempfile
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

MAGIC = b"MBR1"
PROTOCOL_VERSION = 1
PROTOCOL_VERSION_V2 = 2
HEADER = struct.Struct("!4sHHIIi")
DEFAULT_PORT = 27183
DEFAULT_TIMEOUT = 30.0
TOKEN_SIZE = 32
MAX_BATCH = 128
MAX_READ_SIZE = 256
#: Batch read mode, carried in bit 0 of the batch request's read-flags field.
READ_MODE_ACCESS_REMOTE_VM = 0
READ_MODE_FOLLOW_PAGE = 1
READ_MODE_MASK = 0x1
MAX_PAYLOAD = 64 * 1024
ALPN_PROTOCOL = "membridge/1"
ALPN_PROTOCOL_V2 = "membridge/2"
CREDENTIAL_MAGIC = b"MBCRD001"
CREDENTIAL_ENTROPY = b"Neno MemBridge credential store v1"
CREDENTIAL_MAX_SIZE = 4 * 1024 * 1024

CMD_AUTH = 1
CMD_PING = 2
CMD_INFO = 3
CMD_BATCH_READ = 4
CMD_TARGET_OPEN = 0x10
CMD_TARGET_CLOSE = 0x11
CMD_TARGET_BATCH_READ = 0x12
CMD_PROCESS_FIND = 0x13
CMD_TARGET_MAPS = 0x14
CMD_PROCESS_SCAN = 0x15
CMD_TARGET_SCAN_MASKED_LE32 = 0x16
CMD_HWBP_ADD = 0x20
CMD_HWBP_ENABLE = 0x21
CMD_HWBP_DISABLE = 0x22
CMD_HWBP_CLEAR = 0x23
CMD_HWBP_GET_HITS = 0x24
CMD_SESSION_RESET = 0x25
CMD_HWBP_ADD_CAPTURE = 0x26
CMD_SW_SAMPLE_ADD = 0x27
CMD_SW_SAMPLE_ENABLE = 0x28
CMD_SW_SAMPLE_DISABLE = 0x29
CMD_SW_SAMPLE_CLEAR = 0x2A
CMD_SW_SAMPLE_GET = 0x2B
CMD_OBSERVER_ADD = 0x34
CMD_OBSERVER_ENABLE = 0x35
CMD_OBSERVER_DISABLE = 0x36
CMD_OBSERVER_CLEAR = 0x37
CMD_OBSERVER_GET = 0x38
CMD_SNAPSHOT_SUBSCRIBE = 0x30
CMD_SNAPSHOT_UPDATE = 0x31
CMD_SNAPSHOT_READ = 0x32
CMD_SNAPSHOT_UNSUBSCRIBE = 0x33

# Commands whose ENOENT result is a routine cleanup race (the object was
# already removed remotely).  Since 2026-09-02 every matched remote error
# keeps the mTLS session alive: the daemon consumed the request and answered
# with a complete, ID-matched response, so the stream stays trustworthy and
# session-fatal conditions are signalled by the daemon closing the
# connection.  This set is retained as the documented recoverable-cleanup
# surface for callers and tests.
CONTROL_PLANE_ENOENT_COMMANDS = frozenset(
    {
        CMD_TARGET_CLOSE,
        CMD_HWBP_ENABLE,
        CMD_HWBP_DISABLE,
        CMD_HWBP_CLEAR,
        CMD_SW_SAMPLE_ENABLE,
        CMD_SW_SAMPLE_DISABLE,
        CMD_SW_SAMPLE_CLEAR,
        CMD_OBSERVER_ENABLE,
        CMD_OBSERVER_DISABLE,
        CMD_OBSERVER_CLEAR,
        CMD_SNAPSHOT_UNSUBSCRIBE,
    }
)

CAP_PROTOCOL_V2 = 1 << 5
CAP_UNIFIED_DEVICE = 1 << 6
CAP_TARGET_HANDLES = 1 << 7
CAP_HWBP_CONTROL = 1 << 8
CAP_HWBP_HITS = 1 << 9
CAP_READ_DISCOVERY = 1 << 10
CAP_PROCESS_SCAN = 1 << 11
CAP_TARGET_SCAN_MASKED_LE32 = 1 << 17
CAP_SNAPSHOT_STREAM = 1 << 12
CAP_HWBP_HIT_MEMORY = 1 << 13
CAP_SW_SAMPLING = 1 << 14
CAP_PTRACE_OBSERVER = 1 << 15
CAP_MEM_FOLLOW_PAGE = 1 << 16
PROTOCOL_V2_CAPABILITIES = 0x3FF
MAX_TARGETS = 16
MAX_BREAKPOINTS = 16
MAX_SAMPLERS = 16
MAX_HITS = 64
MAX_DISCOVERED_PROCESSES = 16
MAX_DISCOVERED_MAPS = 128
PROCESS_NAME_SIZE = 16
MAP_NAME_SIZE = 64

# PROCESS_SCAN constants
SCAN_PATTERN_MAX = 128
SCAN_CMDLINE_SIZE = 64
SCAN_RECORD_SIZE = 96
SCAN_REQUEST_BASE_SIZE = 8
SCAN_REPLY_BASE_SIZE = 4
MAX_SCAN_RESULTS = 32
SCAN_F_IGNORE_CASE = 0x0001

# TARGET_SCAN_MASKED_LE32 constants
TARGET_SCAN_REQUEST_SIZE = 40
TARGET_SCAN_REPLY_BASE_SIZE = 8
TARGET_SCAN_RESULT_SIZE = 8
TARGET_SCAN_F_EXEC_ONLY = 0x0001
TARGET_SCAN_F_ALIGNED_4 = 0x0002
TARGET_SCAN_R_TRUNCATED = 0x00000001
MAX_TARGET_SCAN_RESULTS = 4096

# Default whitelist for game process discovery (cmdline substrings)
DEFAULT_SCAN_WHITELIST = [
    "com.tencent.tmgp",
    "tencent.tmgp.d",
    "mgp.dfm",
    "UE4Game",
    "MainThread-UE4",
    "libUE4.so",
    "com.epicgames",
    "UnrealGame",
]
MAP_RESULT_MORE = 1
MAP_FILE = 1 << 4
MAP_KNOWN_FLAGS = 0x1F
HIT_RECORD_SIZE = 352
HIT_CAPTURE_RECORD_SIZE = 1072
HWBP_CAPTURE_VERSION = 1
HIT_CAPTURE_VERSION = 2
HWBP_CAPTURE_MAX_ITEMS = 8
HWBP_CAPTURE_ITEM_MAX = 256
HWBP_CAPTURE_DATA_MAX = 512
HWBP_CAPTURE_MAX_HITS = 61
HWBP_CAPTURE_REG_SP = 31
HWBP_CAPTURE_REG_PC = 32
HWBP_CAPTURE_ABSOLUTE = 1
HWBP_CAPTURE_REGISTER = 2
SAMPLE_RECORD_SIZE = 328
SAMPLE_RECORD_VERSION = 1
SAMPLE_RECORD_FRAME_SIZE = 352
SAMPLE_RECORD_FRAME_VERSION = 2
SAMPLE_PERIOD_MIN_NS = 100_000
SAMPLE_PERIOD_MAX_NS = 100_000_000
SAMPLE_CONFIG_F_PC_FILTER = 1
SAMPLE_CONFIG_F_FRAME_CAPTURE = 2
SAMPLE_GET_F_FRAME_RECORD = 1
SAMPLE_F_USER_MODE = 1
SAMPLE_F_PC_FILTER_MATCH = 2
SAMPLE_F_FRAME_ATTEMPTED = 4
SAMPLE_F_FRAME_CAPTURED = 8
SAMPLE_FRAME_SIZE = 16
OBSERVER_RECORD_SIZE = 392
OBSERVER_RECORD_VERSION = 1
OBSERVER_X2_SIZE = 12
OBSERVER_CONFIG_F_TID_FILTER = 1
OBSERVER_CONFIG_F_CONFIGURED_RANGE = 2
OBSERVER_CONFIG_F_TRIGGER_RANGE = 4
OBSERVER_F_USER_MODE = 1
OBSERVER_F_X2_CAPTURED = 2
MAX_ERRNO = 4095
SESSION_LEASE_MS = 5000
MAX_WAIT_MS = 1000
SNAPSHOT_STREAM_VERSION = 1
SNAPSHOT_RING_SLOTS = 8
SNAPSHOT_FLAG_DROPPED = 1
SNAPSHOT_FLAG_OVERRUN = 2
SNAPSHOT_FLAG_STOPPED = 4
SNAPSHOT_REPLY_BASE_SIZE = 64
HIT_RESPONSE_HEADER = struct.Struct("!QHHIQQQ")
# 64-byte hit header, X0-X30, SP/PC/PSTATE/orig_x0, syscallno, reserved.
HIT_RECORD = struct.Struct("!IIQQQQiiIIII31QQQQQiI")
HIT_CAPTURE_HEADER = struct.Struct("!IHHII")
HIT_CAPTURE_RESULT = struct.Struct("!QIiII")
HWBP_CAPTURE_DESCRIPTOR = struct.Struct("!HHHHQq")
SAMPLE_RECORD = struct.Struct("!IIQQiiII31QQQQQiI")
SAMPLE_RECORD_FRAME = struct.Struct("!IIQQiiII31QQQQQiI16siI")
OBSERVER_RECORD = struct.Struct("!IIQQQQiiIIIIQQiI31QQQQQiI12sI")
PROCESS_RECORD = struct.Struct("!IIQ16s")
SCAN_RECORD = struct.Struct("!IIQ16s64s")
MAP_RECORD = struct.Struct("!QQQIHH64s")

if HIT_RECORD.size != HIT_RECORD_SIZE:
    raise RuntimeError("HWBP hit record layout is not 352 bytes")
if (
    HIT_CAPTURE_HEADER.size != 16
    or HIT_CAPTURE_RESULT.size != 24
    or HWBP_CAPTURE_DESCRIPTOR.size != 24
):
    raise RuntimeError("HWBP capture wire layout is invalid")
if PROCESS_RECORD.size != 32 or MAP_RECORD.size != 96:
    raise RuntimeError("read discovery record layout is invalid")
if SCAN_RECORD.size != SCAN_RECORD_SIZE:
    raise RuntimeError("process scan record layout is not 96 bytes")
if SAMPLE_RECORD.size != SAMPLE_RECORD_SIZE:
    raise RuntimeError("software sample record layout is not 328 bytes")
if SAMPLE_RECORD_FRAME.size != SAMPLE_RECORD_FRAME_SIZE:
    raise RuntimeError("software sample frame record layout is not 352 bytes")
if OBSERVER_RECORD.size != OBSERVER_RECORD_SIZE:
    raise RuntimeError("observer record layout is not 392 bytes")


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
    max_targets: int = 0
    max_breakpoints: int = 0
    max_hits: int = 0
    hit_record_size: int = 0
    session_lease_ms: int = 0
    max_wait_ms: int = 0


@dataclass(frozen=True)
class ReadResult:
    address: int
    requested_size: int
    status: int
    data: bytes


@dataclass(frozen=True)
class SnapshotSample:
    stream_id: int
    sequence: int
    timestamp_ns: int
    descriptor_generation: int
    results: tuple[ReadResult, ...]
    flags: int
    dropped: int
    ioctl_us: int
    encode_us: int
    send_us: int
    sample_interval_us: int
    queue_depth: int


class SnapshotSubscription:
    def __init__(
        self,
        client: "MemBridgeClient",
        stream_id: int,
        descriptor_generation: int,
        target_handle: int,
        descriptors: list[tuple[int, int]],
        fallback: bool,
    ) -> None:
        self._client = client
        self.stream_id = stream_id
        self.descriptor_generation = descriptor_generation
        self.target_handle = target_handle
        self.descriptors = list(descriptors)
        self.fallback = fallback
        self._sequence = 0
        self._closed = False

    def update(self, descriptors: Iterable[tuple[int, int]]) -> int:
        generation = self._client.snapshot_update(self, descriptors)
        self.descriptor_generation = generation
        return generation

    def read(self, *, after_sequence: int | None = None,
             wait_ms: int = MAX_WAIT_MS) -> SnapshotSample:
        return self._client.snapshot_read(
            self, after_sequence=self._sequence if after_sequence is None else after_sequence,
            wait_ms=wait_ms,
        )

    def close(self) -> None:
        if not self._closed:
            self._client.snapshot_unsubscribe(self)
            self._closed = True

    def __enter__(self) -> "SnapshotSubscription":
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.close()


@dataclass(frozen=True)
class TargetHandle:
    handle: int
    starttime: int


@dataclass(frozen=True)
class ProcessIdentity:
    pid: int
    starttime: int
    name: str


@dataclass(frozen=True)
class ProcessScanResult:
    pid: int
    starttime: int
    comm: str
    cmdline: str


@dataclass(frozen=True)
class GameProcessInfo:
    """Full game process discovery result with libUE4.so base."""
    pid: int
    starttime: int
    comm: str
    cmdline: str
    libue4_base: int | None = None
    libue4_end: int | None = None


@dataclass(frozen=True)
class MemoryMap:
    start: int
    end: int
    file_offset: int
    flags: int
    name: str


@dataclass(frozen=True)
class MemoryMapPage:
    next_after_start: int
    more: bool
    mappings: tuple[MemoryMap, ...]


@dataclass(frozen=True)
class MaskedScanResult:
    start: int
    end: int
    word_mask: int
    word_value: int
    addresses: tuple[int, ...]
    truncated: bool


class BreakpointType(enum.IntEnum):
    READ = 1
    WRITE = 2
    READ_WRITE = 3
    EXECUTE = 4


@dataclass(frozen=True)
class HwbpMemoryCapture:
    mode: int
    register_index: int
    size: int
    address: int = 0
    offset: int = 0

    @classmethod
    def absolute(cls, address: int, size: int) -> HwbpMemoryCapture:
        return cls(HWBP_CAPTURE_ABSOLUTE, 0, size, address, 0)

    @classmethod
    def register_relative(
        cls, register: int | str, offset: int, size: int
    ) -> HwbpMemoryCapture:
        return cls(
            HWBP_CAPTURE_REGISTER,
            cls._register_number(register),
            size,
            0,
            offset,
        )

    @classmethod
    def register(
        cls, register: int | str, offset: int, size: int
    ) -> HwbpMemoryCapture:
        return cls.register_relative(register, offset, size)

    @staticmethod
    def _register_number(register: int | str) -> int:
        if isinstance(register, str):
            normalized = register.strip().lower()
            if normalized == "sp":
                return HWBP_CAPTURE_REG_SP
            if normalized == "pc":
                return HWBP_CAPTURE_REG_PC
            if normalized.startswith("x") and normalized[1:].isdigit():
                register = int(normalized[1:])
            else:
                raise ValueError("register must be X0..X30, SP, or PC")
        if not isinstance(register, int) or not 0 <= register <= HWBP_CAPTURE_REG_PC:
            raise ValueError("register must be X0..X30, SP, or PC")
        return register


@dataclass(frozen=True)
class HwbpMemoryResult:
    address: int
    requested_size: int
    status: int
    data_size: int
    data: bytes


@dataclass(frozen=True)
class HwbpHit:
    version: int
    breakpoint_id: int
    sequence: int
    timestamp_ns: int
    configured_address: int
    trigger_address: int
    tgid: int
    tid: int
    cpu: int
    breakpoint_type: int
    length: int
    flags: int
    registers: tuple[int, ...]
    sp: int
    pc: int
    pstate: int
    orig_x0: int
    syscallno: int
    captures: tuple[HwbpMemoryResult, ...] = ()


@dataclass(frozen=True)
class HwbpHitBatch:
    breakpoint_handle: int
    next_sequence: int
    oldest_sequence: int
    dropped: int
    hits: tuple[HwbpHit, ...]


@dataclass(frozen=True)
class SoftwareSample:
    version: int
    sampler_id: int
    sequence: int
    timestamp_ns: int
    tgid: int
    tid: int
    cpu: int
    flags: int
    registers: tuple[int, ...]
    sp: int
    pc: int
    pstate: int
    orig_x0: int
    syscallno: int
    frame_data: bytes = b""
    frame_status: int = 0
    frame_size: int = 0


@dataclass(frozen=True)
class SoftwareSampleBatch:
    sampler_handle: int
    next_sequence: int
    oldest_sequence: int
    dropped: int
    samples: tuple[SoftwareSample, ...]


@dataclass(frozen=True)
class PtraceObserverRecord:
    version: int
    flags: int
    sequence: int
    timestamp_ns: int
    configured_address: int
    trigger_address: int
    tgid: int
    tid: int
    cpu: int
    breakpoint_type: int
    length: int
    starttime: int
    x2_address: int
    x2_status: int
    registers: tuple[int, ...]
    sp: int
    pc: int
    pstate: int
    orig_x0: int
    syscallno: int
    x2_data: bytes


@dataclass(frozen=True)
class PtraceObserverBatch:
    observer_handle: int
    next_sequence: int
    oldest_sequence: int
    dropped: int
    records: tuple[PtraceObserverRecord, ...]


@dataclass(frozen=True)
class StoredCredentials:
    device_serial: str
    generation: str
    server_name: str
    token: bytes
    ca_pem: bytes
    client_cert_pem: bytes
    client_key_pem: bytes


def create_tls_context(
    ca_path: Path,
    cert_path: Path,
    key_path: Path,
    *,
    protocol_version: int = PROTOCOL_VERSION,
) -> ssl.SSLContext:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.verify_mode = ssl.CERT_REQUIRED
    context.check_hostname = True
    context.keylog_filename = None
    context.load_verify_locations(cafile=str(ca_path))
    context.load_cert_chain(certfile=str(cert_path), keyfile=str(key_path))
    context.set_alpn_protocols([_alpn_for_version(protocol_version)])
    return context


def create_tls_context_pem(
    credentials: StoredCredentials,
    *,
    protocol_version: int = PROTOCOL_VERSION,
) -> ssl.SSLContext:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.verify_mode = ssl.CERT_REQUIRED
    context.check_hostname = True
    context.keylog_filename = None
    context.load_verify_locations(cadata=credentials.ca_pem.decode("ascii"))
    with tempfile.TemporaryDirectory(prefix="membridge-tls-") as directory:
        os.chmod(directory, 0o700)
        cert_path = Path(directory) / "client-cert.pem"
        key_path = Path(directory) / "client-key.pem"
        _write_private_temp(cert_path, credentials.client_cert_pem)
        _write_private_temp(key_path, credentials.client_key_pem)
        context.load_cert_chain(certfile=str(cert_path), keyfile=str(key_path))
    context.set_alpn_protocols([_alpn_for_version(protocol_version)])
    return context


def _alpn_for_version(protocol_version: int) -> str:
    if protocol_version == PROTOCOL_VERSION:
        return ALPN_PROTOCOL
    if protocol_version == PROTOCOL_VERSION_V2:
        return ALPN_PROTOCOL_V2
    raise ValueError("protocol version must be 1 or 2")


def _validate_source_ipv4(value: str) -> str:
    try:
        address = ipaddress.ip_address(value)
    except ValueError as error:
        raise ValueError("source address must be a numeric IPv4 address") from error
    if not isinstance(address, ipaddress.IPv4Address) or address.is_unspecified:
        raise ValueError("source address must be a nonzero numeric IPv4 address")
    return str(address)


def _write_private_temp(path: Path, data: bytes) -> None:
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    try:
        with os.fdopen(descriptor, "wb", closefd=True) as file:
            file.write(data)
    except BaseException:
        try:
            os.close(descriptor)
        except OSError:
            pass
        raise


def load_credential_store(path: Path) -> StoredCredentials:
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_size <= len(CREDENTIAL_MAGIC):
        raise ValueError("credential store must be a nonempty regular file")
    if info.st_size > CREDENTIAL_MAX_SIZE:
        raise ValueError("credential store exceeds 4 MiB")
    encrypted = path.read_bytes()
    if not encrypted.startswith(CREDENTIAL_MAGIC):
        raise ValueError("credential store header is invalid")
    payload = _dpapi_unprotect(encrypted[len(CREDENTIAL_MAGIC) :])
    try:
        return _parse_credential_payload(payload)
    finally:
        if isinstance(payload, bytearray):
            payload[:] = b"\x00" * len(payload)


def _parse_credential_payload(payload: bytes | bytearray) -> StoredCredentials:
    try:
        document = json.loads(payload)
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise ValueError("credential store payload is not valid UTF-8 JSON") from exc
    if not isinstance(document, dict) or set(document) != {
        "schema",
        "device_serial",
        "generation",
        "server_name",
        "created_utc",
        "files",
    }:
        raise ValueError("credential store payload contract is invalid")
    if document["schema"] != 1:
        raise ValueError("credential store schema is unsupported")
    device_serial = document["device_serial"]
    generation = document["generation"]
    server_name = document["server_name"]
    created_utc = document["created_utc"]
    if not isinstance(device_serial, str) or not re.fullmatch(r"[A-Za-z0-9._:-]{1,128}", device_serial):
        raise ValueError("credential store device serial is invalid")
    if not isinstance(generation, str) or not re.fullmatch(r"[a-z0-9-]{1,64}", generation):
        raise ValueError("credential store generation is invalid")
    if (
        not isinstance(server_name, str)
        or len(server_name) > 253
        or not re.fullmatch(
            r"(?=.{1,253}\Z)(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?",
            server_name,
        )
    ):
        raise ValueError("credential store server name is invalid")
    if not isinstance(created_utc, str) or not re.fullmatch(
        r"\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z", created_utc
    ):
        raise ValueError("credential store creation time is invalid")
    files = document["files"]
    expected_files = {
        "ca-cert.pem",
        "client-cert.pem",
        "client-key.pem",
        "membridge.token",
    }
    if not isinstance(files, dict) or set(files) != expected_files:
        raise ValueError("credential store file contract is invalid")

    decoded: dict[str, bytes] = {}
    for name in expected_files:
        value = files[name]
        if not isinstance(value, str):
            raise ValueError(f"credential store {name} is not base64 text")
        try:
            decoded[name] = base64.b64decode(value, validate=True)
        except ValueError as exc:
            raise ValueError(f"credential store {name} is invalid base64") from exc
        if not decoded[name] or len(decoded[name]) > 1 << 20:
            raise ValueError(f"credential store {name} has an invalid size")
    if len(decoded["membridge.token"]) != TOKEN_SIZE:
        raise ValueError("credential store token must contain exactly 32 bytes")
    for name in ("ca-cert.pem", "client-cert.pem", "client-key.pem"):
        if b"-----BEGIN " not in decoded[name] or b"\x00" in decoded[name]:
            raise ValueError(f"credential store {name} is not PEM")
    return StoredCredentials(
        device_serial=device_serial,
        generation=generation,
        server_name=server_name,
        token=decoded["membridge.token"],
        ca_pem=decoded["ca-cert.pem"],
        client_cert_pem=decoded["client-cert.pem"],
        client_key_pem=decoded["client-key.pem"],
    )


def _dpapi_unprotect(encrypted: bytes) -> bytearray:
    if os.name != "nt":
        raise OSError("DPAPI credential stores are only supported on Windows")

    from ctypes import wintypes

    class DataBlob(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("data", ctypes.POINTER(ctypes.c_ubyte))]

    def blob(data: bytes) -> tuple[DataBlob, ctypes.Array[ctypes.c_ubyte]]:
        buffer = (ctypes.c_ubyte * len(data)).from_buffer_copy(data)
        return DataBlob(len(data), ctypes.cast(buffer, ctypes.POINTER(ctypes.c_ubyte))), buffer

    crypt32 = ctypes.WinDLL("crypt32.dll", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32.dll", use_last_error=True)
    unprotect = crypt32.CryptUnprotectData
    unprotect.argtypes = [
        ctypes.POINTER(DataBlob),
        ctypes.c_void_p,
        ctypes.POINTER(DataBlob),
        ctypes.c_void_p,
        ctypes.c_void_p,
        wintypes.DWORD,
        ctypes.POINTER(DataBlob),
    ]
    unprotect.restype = wintypes.BOOL
    local_free = kernel32.LocalFree
    local_free.argtypes = [ctypes.c_void_p]
    local_free.restype = ctypes.c_void_p

    input_blob, input_buffer = blob(encrypted)
    entropy_blob, entropy_buffer = blob(CREDENTIAL_ENTROPY)
    output_blob = DataBlob()
    if not unprotect(
        ctypes.byref(input_blob),
        None,
        ctypes.byref(entropy_blob),
        None,
        None,
        0,
        ctypes.byref(output_blob),
    ):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        return bytearray(ctypes.string_at(output_blob.data, output_blob.size))
    finally:
        local_free(output_blob.data)
        del input_buffer, entropy_buffer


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
        protocol_version: int = PROTOCOL_VERSION,
        source_address: str | None = None,
    ) -> None:
        if len(token) != TOKEN_SIZE:
            raise ValueError(f"token must contain exactly {TOKEN_SIZE} bytes")
        if (tls_context is None) != (server_name is None):
            raise ValueError("tls_context and server_name must be provided together")
        expected_alpn = _alpn_for_version(protocol_version)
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
        self._protocol_version = protocol_version
        self._expected_alpn = expected_alpn
        self._source_address = (
            (_validate_source_ipv4(source_address), 0)
            if source_address is not None
            else None
        )
        self._socket: socket.socket | None = None
        self._next_request_id = 1
        self._request_lock = threading.RLock()
        self._capture_breakpoints: set[int] = set()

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
                (self._host, self._port),
                timeout=self._timeout,
                source_address=self._source_address,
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
                    if sock.selected_alpn_protocol() != self._expected_alpn:
                        raise ssl.SSLError(
                            f"server did not negotiate ALPN {self._expected_alpn!r}"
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
                    self._protocol_version,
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
                if magic != MAGIC or version != self._protocol_version:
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
                # A matched remote error is a complete protocol result: the
                # request was consumed and the full response header/payload
                # was drained above, so the stream remains byte-aligned.
                # The daemon itself closes the connection for session-fatal
                # statuses; that surfaces as a transport error on the next
                # request.  Closing here for recoverable results (ENOENT,
                # EAGAIN, EBUSY, ENOSPC, ESTALE, ...) rotated the daemon
                # session and destroyed every target, snapshot stream and
                # HWBP handle owned by the caller.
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
        if self._protocol_version == PROTOCOL_VERSION:
            if len(payload) != 16:
                self._protocol_error(f"invalid info response size: {len(payload)}")
            daemon_version, protocol_version, capabilities, max_batch, max_size, port, reserved = (
                struct.unpack("!HHIHHHH", payload)
            )
            if protocol_version != PROTOCOL_VERSION or reserved:
                self._protocol_error("invalid info response")
            return BridgeInfo(
                daemon_version=daemon_version,
                protocol_version=protocol_version,
                capabilities=capabilities,
                max_batch=max_batch,
                max_read_size=max_size,
                port=port,
            )

        if len(payload) != 32:
            self._protocol_error(f"invalid protocol v2 info size: {len(payload)}")
        fields = struct.unpack("!HHI10HI", payload)
        (
            daemon_version,
            protocol_version,
            capabilities,
            max_batch,
            max_size,
            port,
            max_targets,
            max_breakpoints,
            max_hits,
            hit_record_size,
            session_lease_ms,
            max_wait_ms,
            reserved16,
            reserved32,
        ) = fields
        if (
            daemon_version != 3
            or protocol_version != PROTOCOL_VERSION_V2
            or capabilities & PROTOCOL_V2_CAPABILITIES != PROTOCOL_V2_CAPABILITIES
            or max_batch != MAX_BATCH
            or max_size != MAX_READ_SIZE
            or port != 0
            or max_targets != MAX_TARGETS
            or max_breakpoints != MAX_BREAKPOINTS
            or max_hits != MAX_HITS
            or hit_record_size != HIT_RECORD_SIZE
            or session_lease_ms != SESSION_LEASE_MS
            or max_wait_ms != MAX_WAIT_MS
            or reserved16
            or reserved32
        ):
            self._protocol_error("invalid protocol v2 info contract")
        return BridgeInfo(
            daemon_version=daemon_version,
            protocol_version=protocol_version,
            capabilities=capabilities,
            max_batch=max_batch,
            max_read_size=max_size,
            port=port,
            max_targets=max_targets,
            max_breakpoints=max_breakpoints,
            max_hits=max_hits,
            hit_record_size=hit_record_size,
            session_lease_ms=session_lease_ms,
            max_wait_ms=max_wait_ms,
        )

    def batch_read(
        self,
        pid: int,
        requests: Iterable[tuple[int, int]],
        *,
        read_mode: int = READ_MODE_ACCESS_REMOTE_VM,
    ) -> list[ReadResult]:
        items = list(requests)
        if not 1 <= pid <= 0x7FFFFFFF:
            raise ValueError("pid must be between 1 and INT32_MAX")
        self._validate_read_items(items)

        if self._protocol_version == PROTOCOL_VERSION_V2:
            with self.target(pid) as target:
                return target.batch_read(items, read_mode=read_mode)

        if read_mode != READ_MODE_ACCESS_REMOTE_VM:
            raise MemBridgeError(
                "read_mode=1 requires protocol v2; v1 supports mode 0 only"
            )

        payload = bytearray(struct.pack("!IHH", pid, len(items), 0))
        for address, size in items:
            payload.extend(struct.pack("!QHH", address, size, 0))

        response = self._request(CMD_BATCH_READ, bytes(payload))
        return self._parse_batch_response(items, response)

    def target(
        self, pid: int, *, expected_starttime: int = 0
    ) -> TargetContext:
        self._require_v2()
        return TargetContext(self, pid, expected_starttime)

    def open_target(self, pid: int, *, expected_starttime: int = 0) -> TargetHandle:
        self._require_v2()
        if not 1 <= pid <= 0x7FFFFFFF:
            raise ValueError("pid must be between 1 and INT32_MAX")
        if not 0 <= expected_starttime <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError("expected_starttime must fit in uint64")
        response = self._request(
            CMD_TARGET_OPEN,
            struct.pack("!IIQ", pid, 0, expected_starttime),
        )
        if len(response) != 16:
            self._protocol_error("invalid TARGET_OPEN response size")
        handle, observed_starttime = struct.unpack("!QQ", response)
        if handle == 0 or observed_starttime == 0:
            self._protocol_error("invalid TARGET_OPEN response")
        if expected_starttime and observed_starttime != expected_starttime:
            self._protocol_error("TARGET_OPEN starttime mismatch")
        return TargetHandle(handle, observed_starttime)

    def close_target(self, target_handle: int | TargetHandle) -> None:
        self._require_v2()
        handle = self._target_handle_value(target_handle)
        response = self._request(CMD_TARGET_CLOSE, struct.pack("!Q", handle))
        if response:
            self._protocol_error("TARGET_CLOSE response must be empty")

    def find_processes(self, name: str) -> tuple[ProcessIdentity, ...]:
        self._require_v2()
        encoded_name = self._process_name_payload(name)
        response = self._request(CMD_PROCESS_FIND, encoded_name)
        if len(response) < 4:
            self._protocol_error("truncated PROCESS_FIND response")
        count, reserved = struct.unpack_from("!HH", response)
        if (
            count > MAX_DISCOVERED_PROCESSES
            or reserved
            or len(response) != 4 + count * PROCESS_RECORD.size
        ):
            self._protocol_error("invalid PROCESS_FIND response metadata")
        identities: list[ProcessIdentity] = []
        offset = 4
        for _ in range(count):
            pid, record_reserved, starttime, record_name = PROCESS_RECORD.unpack_from(
                response, offset
            )
            offset += PROCESS_RECORD.size
            if (
                not 1 <= pid <= 0x7FFFFFFF
                or record_reserved
                or not starttime
                or record_name != encoded_name
            ):
                self._protocol_error("invalid PROCESS_FIND record")
            identities.append(ProcessIdentity(pid, starttime, name))
        return tuple(identities)

    def scan_processes(
        self, pattern: str, *, ignore_case: bool = False
    ) -> tuple[ProcessScanResult, ...]:
        """Run PROCESS_SCAN when the endpoint explicitly advertises it."""
        self._require_v2()
        if not (self.info().capabilities & CAP_PROCESS_SCAN):
            raise MemBridgeError("PROCESS_SCAN is not advertised by this endpoint")
        encoded = pattern.encode("utf-8")
        if not 1 <= len(encoded) <= SCAN_PATTERN_MAX:
            raise ValueError(f"pattern must encode to 1..{SCAN_PATTERN_MAX} bytes")
        if b"\x00" in encoded:
            raise ValueError("pattern must not contain NUL")
        flags = SCAN_F_IGNORE_CASE if ignore_case else 0
        request = struct.pack("!HHI", len(encoded), flags, 0) + encoded
        response = self._request(CMD_PROCESS_SCAN, request)
        if len(response) < SCAN_REPLY_BASE_SIZE:
            self._protocol_error("truncated PROCESS_SCAN response")
        count, reserved = struct.unpack_from("!HH", response)
        if (
            count > MAX_SCAN_RESULTS
            or reserved
            or len(response) != SCAN_REPLY_BASE_SIZE + count * SCAN_RECORD.size
        ):
            self._protocol_error("invalid PROCESS_SCAN response metadata")
        results: list[ProcessScanResult] = []
        offset = SCAN_REPLY_BASE_SIZE
        for _ in range(count):
            pid, rec_reserved, starttime, comm_raw, cmdline_raw = (
                SCAN_RECORD.unpack_from(response, offset)
            )
            offset += SCAN_RECORD.size
            if not 1 <= pid <= 0x7FFFFFFF or rec_reserved or not starttime:
                self._protocol_error("invalid PROCESS_SCAN record")
            comm = comm_raw.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
            cmdline = cmdline_raw.split(b"\x00", 1)[0].decode("utf-8", errors="replace")
            results.append(ProcessScanResult(pid, starttime, comm, cmdline))
        return tuple(results)

    def scan_whitelist(
        self,
        patterns: list[str] | None = None,
        *,
        ignore_case: bool = True,
    ) -> tuple[ProcessScanResult, ...]:
        """Scan for all patterns in the whitelist, deduplicated by (pid, starttime)."""
        if patterns is None:
            patterns = DEFAULT_SCAN_WHITELIST
        seen: set[tuple[int, int]] = set()
        results: list[ProcessScanResult] = []
        for pattern in patterns:
            for hit in self.scan_processes(pattern, ignore_case=ignore_case):
                key = (hit.pid, hit.starttime)
                if key not in seen:
                    seen.add(key)
                    results.append(hit)
        return tuple(results)

    def find_game_processes(
        self,
        patterns: list[str] | None = None,
        *,
        lib_name: str = "libUE4.so",
        ignore_case: bool = True,
    ) -> tuple[GameProcessInfo, ...]:
        """Discover game processes and resolve libUE4.so base via TARGET_MAPS."""
        hits = self.scan_whitelist(patterns, ignore_case=ignore_case)
        results: list[GameProcessInfo] = []
        for hit in hits:
            libue4_base = None
            libue4_end = None
            try:
                with self.target(hit.pid, expected_starttime=hit.starttime) as target:
                    after_start = 0
                    while True:
                        page = target.maps(after_start=after_start)
                        for m in page.maps:
                            if lib_name in m.name:
                                libue4_base = m.start
                                libue4_end = m.end
                                break
                        if libue4_base is not None or not page.has_more:
                            break
                        after_start = page.next_after_start
            except (MemBridgeError, OSError):
                pass
            results.append(
                GameProcessInfo(
                    pid=hit.pid,
                    starttime=hit.starttime,
                    comm=hit.comm,
                    cmdline=hit.cmdline,
                    libue4_base=libue4_base,
                    libue4_end=libue4_end,
                )
            )
        return tuple(results)

    def target_maps(
        self,
        target_handle: int | TargetHandle,
        *,
        after_start: int = 0,
        capacity: int = MAX_DISCOVERED_MAPS,
    ) -> MemoryMapPage:
        self._require_v2()
        handle = self._target_handle_value(target_handle)
        self._validate_uint64(after_start, "after_start")
        if not 1 <= capacity <= MAX_DISCOVERED_MAPS:
            raise ValueError(f"capacity must be 1..{MAX_DISCOVERED_MAPS}")
        response = self._request(
            CMD_TARGET_MAPS,
            struct.pack("!QQHHI", handle, after_start, capacity, 0, 0),
        )
        if len(response) < 16:
            self._protocol_error("truncated TARGET_MAPS response")
        next_after_start, count, record_size, flags = struct.unpack_from(
            "!QHHI", response
        )
        if (
            count > capacity
            or record_size != MAP_RECORD.size
            or flags & ~MAP_RESULT_MORE
            or bool(next_after_start) != bool(flags)
            or len(response) != 16 + count * MAP_RECORD.size
        ):
            self._protocol_error("invalid TARGET_MAPS response metadata")

        mappings: list[MemoryMap] = []
        previous_start = after_start
        offset = 16
        for _ in range(count):
            (
                start,
                end,
                file_offset,
                map_flags,
                name_length,
                record_reserved,
                raw_name,
            ) = MAP_RECORD.unpack_from(response, offset)
            offset += MAP_RECORD.size
            if (
                not start
                or end <= start
                or start <= previous_start
                or map_flags & ~MAP_KNOWN_FLAGS
                or name_length >= MAP_NAME_SIZE
                or record_reserved
                or raw_name[name_length]
                or any(raw_name[name_length + 1 :])
                or (
                    not (map_flags & MAP_FILE)
                    and (file_offset or name_length)
                )
            ):
                self._protocol_error("invalid TARGET_MAPS record")
            mappings.append(
                MemoryMap(
                    start=start,
                    end=end,
                    file_offset=file_offset,
                    flags=map_flags,
                    name=raw_name[:name_length].decode("utf-8", "surrogateescape"),
                )
            )
            previous_start = start
        if flags and (not mappings or next_after_start != mappings[-1].start):
            self._protocol_error("invalid TARGET_MAPS page cursor")
        return MemoryMapPage(
            next_after_start=next_after_start,
            more=bool(flags),
            mappings=tuple(mappings),
        )

    def target_scan_masked_le32(
        self,
        target_handle: int | TargetHandle,
        start: int,
        end: int,
        word_mask: int,
        word_value: int,
        *,
        max_results: int = MAX_TARGET_SCAN_RESULTS,
        require_exec: bool = True,
        aligned_4: bool = True,
    ) -> MaskedScanResult:
        """Run the optional read-only live instruction scan.

        The endpoint must advertise the capability; this method never falls
        back to client-side bulk reads.  The daemon binds the request to the
        target handle and rejects ranges outside its current executable maps.
        """
        self._require_v2()
        if not (self.info().capabilities & CAP_TARGET_SCAN_MASKED_LE32):
            raise MemBridgeError(
                "endpoint does not advertise CAP_TARGET_SCAN_MASKED_LE32"
            )
        handle = self._target_handle_value(target_handle)
        for value, name in ((start, "start"), (end, "end")):
            self._validate_uint64(value, name)
        if not start or end <= start:
            raise ValueError("scan range must be non-empty")
        if aligned_4 and ((start | end) & 3):
            raise ValueError("aligned scan range must use 4-byte boundaries")
        if not isinstance(word_mask, int) or not 0 <= word_mask <= 0xFFFFFFFF:
            raise ValueError("word_mask must be a uint32")
        if not isinstance(word_value, int) or not 0 <= word_value <= 0xFFFFFFFF:
            raise ValueError("word_value must be a uint32")
        if not isinstance(max_results, int) or not 1 <= max_results <= MAX_TARGET_SCAN_RESULTS:
            raise ValueError(
                f"max_results must be 1..{MAX_TARGET_SCAN_RESULTS}"
            )
        flags = 0
        if require_exec:
            flags |= TARGET_SCAN_F_EXEC_ONLY
        if aligned_4:
            flags |= TARGET_SCAN_F_ALIGNED_4
        payload = struct.pack(
            "!QQQIIHHI",
            handle,
            start,
            end,
            word_mask,
            word_value,
            max_results,
            flags,
            0,
        )
        if len(payload) != TARGET_SCAN_REQUEST_SIZE:
            raise RuntimeError("TARGET_SCAN_MASKED_LE32 request ABI drift")
        response = self._request(CMD_TARGET_SCAN_MASKED_LE32, payload)
        if len(response) < TARGET_SCAN_REPLY_BASE_SIZE:
            self._protocol_error("truncated TARGET_SCAN_MASKED_LE32 response")
        count, record_size, result_flags = struct.unpack_from("!HHI", response)
        if (
            count > max_results
            or record_size != TARGET_SCAN_RESULT_SIZE
            or result_flags & ~TARGET_SCAN_R_TRUNCATED
            or len(response)
            != TARGET_SCAN_REPLY_BASE_SIZE + count * TARGET_SCAN_RESULT_SIZE
        ):
            self._protocol_error("invalid TARGET_SCAN_MASKED_LE32 response metadata")
        addresses = tuple(
            struct.unpack_from("!Q", response, TARGET_SCAN_REPLY_BASE_SIZE + i * TARGET_SCAN_RESULT_SIZE)[0]
            for i in range(count)
        )
        previous = 0
        for address in addresses:
            if (
                not start <= address < end
                or (aligned_4 and address & 3)
                or (previous and address <= previous)
            ):
                self._protocol_error("invalid TARGET_SCAN_MASKED_LE32 address")
            previous = address
        return MaskedScanResult(
            start=start,
            end=end,
            word_mask=word_mask,
            word_value=word_value,
            addresses=addresses,
            truncated=bool(result_flags & TARGET_SCAN_R_TRUNCATED),
        )

    def batch_read_handle(
        self,
        target_handle: int | TargetHandle,
        requests: Iterable[tuple[int, int]],
        *,
        read_mode: int = READ_MODE_ACCESS_REMOTE_VM,
    ) -> list[ReadResult]:
        self._require_v2()
        handle = self._target_handle_value(target_handle)
        items = list(requests)
        self._validate_read_items(items)
        read_flags = self._resolve_read_mode(read_mode)
        # header: handle, count, read flags (was reserved16), reserved32
        payload = bytearray(
            struct.pack("!QHHI", handle, len(items), read_flags, 0)
        )
        for address, size in items:
            payload.extend(struct.pack("!QHH", address, size, 0))
        response = self._request(CMD_TARGET_BATCH_READ, bytes(payload))
        return self._parse_batch_response(items, response)

    def _resolve_read_mode(self, read_mode: int) -> int:
        """Validate a requested batch read mode against this endpoint.

        Mode 1 is never silently downgraded: it is refused locally when the
        endpoint has not advertised CAP_MEM_FOLLOW_PAGE or when the link is
        protocol v1.
        """
        if not isinstance(read_mode, int) or isinstance(read_mode, bool):
            raise TypeError("read_mode must be an int")
        if read_mode < 0 or read_mode & ~READ_MODE_MASK:
            raise ValueError(f"read_mode must fit in {READ_MODE_MASK:#x}")
        if read_mode == READ_MODE_ACCESS_REMOTE_VM:
            return read_mode
        if self._protocol_version != PROTOCOL_VERSION_V2:
            raise MemBridgeError(
                "read_mode=1 requires protocol v2; v1 supports mode 0 only"
            )
        if not (self.info().capabilities & CAP_MEM_FOLLOW_PAGE):
            raise MemBridgeError(
                "endpoint does not advertise CAP_MEM_FOLLOW_PAGE"
            )
        return read_mode

    def snapshot_subscribe(
        self,
        target_handle: int | TargetHandle,
        descriptors: Iterable[tuple[int, int]],
    ) -> SnapshotSubscription:
        """Subscribe to the v2 fixed-rate snapshot stream.

        Endpoints without CAP_SNAPSHOT_STREAM transparently use one-shot
        TARGET_BATCH_READ responses through the same subscription object.
        """
        self._require_v2()
        handle = self._target_handle_value(target_handle)
        items = list(descriptors)
        self._validate_read_items(items)
        if not (self.info().capabilities & CAP_SNAPSHOT_STREAM):
            return SnapshotSubscription(self, 0, 1, handle, items, True)
        payload = bytearray(struct.pack("!QHH", handle, len(items), SNAPSHOT_STREAM_VERSION))
        for address, size in items:
            payload.extend(struct.pack("!QHH", address, size, 0))
        response = self._request(CMD_SNAPSHOT_SUBSCRIBE, bytes(payload))
        if len(response) != 16:
            self._protocol_error("invalid SNAPSHOT_SUBSCRIBE response size")
        stream_id, generation = struct.unpack("!QQ", response)
        if not stream_id or not generation:
            self._protocol_error("invalid SNAPSHOT_SUBSCRIBE response")
        return SnapshotSubscription(self, stream_id, generation, handle, items, False)

    def snapshot_update(
        self,
        subscription: SnapshotSubscription | int,
        descriptors: Iterable[tuple[int, int]],
    ) -> int:
        self._require_v2()
        items = list(descriptors)
        self._validate_read_items(items)
        if isinstance(subscription, SnapshotSubscription):
            stream_id = subscription.stream_id
            if subscription.fallback:
                subscription.descriptors = items
                subscription.descriptor_generation += 1
                return subscription.descriptor_generation
        else:
            stream_id = subscription
        self._validate_nonzero_uint64(stream_id, "stream_id")
        payload = bytearray(struct.pack("!QHH", stream_id, len(items), SNAPSHOT_STREAM_VERSION))
        for address, size in items:
            payload.extend(struct.pack("!QHH", address, size, 0))
        response = self._request(CMD_SNAPSHOT_UPDATE, bytes(payload))
        if len(response) != 16:
            self._protocol_error("invalid SNAPSHOT_UPDATE response size")
        response_stream, generation = struct.unpack("!QQ", response)
        if response_stream != stream_id or not generation:
            self._protocol_error("invalid SNAPSHOT_UPDATE response")
        if isinstance(subscription, SnapshotSubscription):
            subscription.descriptors = items
        return generation

    def snapshot_read(
        self,
        subscription: SnapshotSubscription | int,
        *,
        after_sequence: int = 0,
        wait_ms: int = MAX_WAIT_MS,
        capacity: int = MAX_BATCH,
    ) -> SnapshotSample:
        self._require_v2()
        if isinstance(subscription, SnapshotSubscription):
            stream_id = subscription.stream_id
            if subscription.fallback:
                started = time.monotonic_ns()
                results = tuple(self.batch_read_handle(subscription.target_handle,
                                                       subscription.descriptors))
                subscription._sequence += 1
                timestamp = time.monotonic_ns()
                return SnapshotSample(
                    stream_id=0,
                    sequence=subscription._sequence,
                    timestamp_ns=timestamp,
                    descriptor_generation=subscription.descriptor_generation,
                    results=results,
                    flags=0,
                    dropped=0,
                    ioctl_us=0,
                    encode_us=0,
                    send_us=int((timestamp - started) / 1000),
                    sample_interval_us=0,
                    queue_depth=0,
                )
        else:
            stream_id = subscription
        self._validate_nonzero_uint64(stream_id, "stream_id")
        self._validate_uint64(after_sequence, "after_sequence")
        if not 0 <= wait_ms <= MAX_WAIT_MS:
            raise ValueError(f"wait_ms must be 0..{MAX_WAIT_MS}")
        if not 1 <= capacity <= MAX_BATCH:
            raise ValueError(f"capacity must be 1..{MAX_BATCH}")
        response = self._request(
            CMD_SNAPSHOT_READ,
            struct.pack(
                "!QQHHI", stream_id, after_sequence, wait_ms, capacity,
                SNAPSHOT_STREAM_VERSION,
            ),
        )
        if len(response) < SNAPSHOT_REPLY_BASE_SIZE + 4:
            self._protocol_error("truncated SNAPSHOT_READ response")
        (
            response_stream,
            sequence,
            timestamp_ns,
            generation,
            count,
            flags,
            dropped,
            ioctl_us,
            encode_us,
            send_us,
            sample_interval_us,
            queue_depth,
            reserved,
        ) = struct.unpack_from("!QQQQHHQIIIIHH", response)
        if (
            response_stream != stream_id
            or sequence <= after_sequence
            or not timestamp_ns
            or not generation
            or not 1 <= count <= MAX_BATCH
            or flags & ~(SNAPSHOT_FLAG_DROPPED | SNAPSHOT_FLAG_OVERRUN | SNAPSHOT_FLAG_STOPPED)
            or queue_depth > SNAPSHOT_RING_SLOTS
            or reserved
        ):
            self._protocol_error("invalid SNAPSHOT_READ metadata")
        results = self._parse_batch_response(
            list(getattr(subscription, "descriptors", [])),
            response[SNAPSHOT_REPLY_BASE_SIZE :],
        )
        if len(results) != count:
            self._protocol_error("SNAPSHOT_READ count mismatch")
        sample = SnapshotSample(
            stream_id=response_stream,
            sequence=sequence,
            timestamp_ns=timestamp_ns,
            descriptor_generation=generation,
            results=tuple(results),
            flags=flags,
            dropped=dropped,
            ioctl_us=ioctl_us,
            encode_us=encode_us,
            send_us=send_us,
            sample_interval_us=sample_interval_us,
            queue_depth=queue_depth,
        )
        if isinstance(subscription, SnapshotSubscription):
            subscription._sequence = sequence
        return sample

    def snapshot_unsubscribe(self, subscription: SnapshotSubscription | int) -> None:
        self._require_v2()
        stream_id = subscription.stream_id if isinstance(subscription, SnapshotSubscription) else subscription
        if isinstance(subscription, SnapshotSubscription) and subscription.fallback:
            subscription._closed = True
            return
        self._validate_nonzero_uint64(stream_id, "stream_id")
        response = self._request(
            CMD_SNAPSHOT_UNSUBSCRIBE,
            struct.pack("!QHHI", stream_id, SNAPSHOT_STREAM_VERSION, 0, 0),
        )
        if response:
            self._protocol_error("SNAPSHOT_UNSUBSCRIBE response must be empty")

    def add_breakpoint(
        self,
        target_handle: int | TargetHandle,
        tid: int,
        address: int,
        breakpoint_type: BreakpointType | int | str,
        length: int,
        *,
        captures: Iterable[HwbpMemoryCapture] | None = None,
    ) -> int:
        self._require_v2()
        handle = self._target_handle_value(target_handle)
        kind = self._breakpoint_type_value(breakpoint_type)
        if not 1 <= tid <= 0x7FFFFFFF:
            raise ValueError("tid must be between 1 and INT32_MAX")
        self._validate_breakpoint(kind, address, length)
        capture_items = tuple(captures or ())
        command = CMD_HWBP_ADD
        payload = bytearray(struct.pack("!QIIQII", handle, tid, kind, address, length, 0))
        if capture_items:
            if not (self.info().capabilities & CAP_HWBP_HIT_MEMORY):
                raise MemBridgeError(
                    "daemon does not advertise atomic HWBP hit-memory capture"
                )
            descriptors, data_size = self._encode_hwbp_captures(capture_items)
            command = CMD_HWBP_ADD_CAPTURE
            payload.extend(
                struct.pack(
                    "!HHHH",
                    HWBP_CAPTURE_VERSION,
                    len(capture_items),
                    data_size,
                    0,
                )
            )
            payload.extend(descriptors)
        response = self._request(
            command,
            bytes(payload),
        )
        if len(response) != 8:
            self._protocol_error("invalid HWBP_ADD response size")
        breakpoint_handle = struct.unpack("!Q", response)[0]
        if breakpoint_handle == 0:
            self._protocol_error("invalid HWBP_ADD response handle")
        if capture_items:
            self._capture_breakpoints.add(breakpoint_handle)
        return breakpoint_handle

    def enable_breakpoint(self, breakpoint_handle: int) -> None:
        self._breakpoint_control(CMD_HWBP_ENABLE, breakpoint_handle)

    def disable_breakpoint(self, breakpoint_handle: int) -> None:
        self._breakpoint_control(CMD_HWBP_DISABLE, breakpoint_handle)

    def clear_breakpoints(self, breakpoint_handle: int = 0) -> None:
        self._require_v2()
        self._validate_uint64(breakpoint_handle, "breakpoint_handle")
        response = self._request(CMD_HWBP_CLEAR, struct.pack("!Q", breakpoint_handle))
        if response:
            self._protocol_error("HWBP_CLEAR response must be empty")
        if breakpoint_handle:
            self._capture_breakpoints.discard(breakpoint_handle)
        else:
            self._capture_breakpoints.clear()

    def get_hits(
        self,
        breakpoint_handle: int,
        *,
        after_sequence: int = 0,
        capacity: int = MAX_HITS,
        wait_ms: int = 0,
    ) -> HwbpHitBatch:
        self._require_v2()
        self._validate_nonzero_uint64(breakpoint_handle, "breakpoint_handle")
        self._validate_uint64(after_sequence, "after_sequence")
        if not 1 <= capacity <= MAX_HITS:
            raise ValueError(f"capacity must be 1..{MAX_HITS}")
        if (
            breakpoint_handle in getattr(self, "_capture_breakpoints", set())
            and capacity > HWBP_CAPTURE_MAX_HITS
        ):
            raise ValueError(
                f"capture breakpoint capacity must be 1..{HWBP_CAPTURE_MAX_HITS}"
            )
        if not 0 <= wait_ms <= MAX_WAIT_MS:
            raise ValueError(f"wait_ms must be 0..{MAX_WAIT_MS}")
        response = self._request(
            CMD_HWBP_GET_HITS,
            struct.pack(
                "!QQHHI",
                breakpoint_handle,
                after_sequence,
                capacity,
                wait_ms,
                0,
            ),
        )
        return self._parse_hit_response(
            breakpoint_handle, after_sequence, capacity, response
        )

    def add_software_sampler(
        self,
        target_handle: int | TargetHandle,
        tid: int,
        *,
        period_ns: int = 500_000,
        pc_start: int = 0,
        pc_end: int = 0,
        frame_capture: bool = False,
    ) -> int:
        self._require_v2()
        if not (self.info().capabilities & CAP_SW_SAMPLING):
            raise MemBridgeError("daemon does not advertise software sampling")
        if not isinstance(frame_capture, bool):
            raise ValueError("frame_capture must be bool")
        handle = self._target_handle_value(target_handle)
        if not 1 <= tid <= 0x7FFFFFFF:
            raise ValueError("tid must be between 1 and INT32_MAX")
        if not SAMPLE_PERIOD_MIN_NS <= period_ns <= SAMPLE_PERIOD_MAX_NS:
            raise ValueError(
                f"period_ns must be {SAMPLE_PERIOD_MIN_NS}..{SAMPLE_PERIOD_MAX_NS}"
            )
        self._validate_uint64(pc_start, "pc_start")
        self._validate_uint64(pc_end, "pc_end")
        if bool(pc_start) != bool(pc_end) or (pc_start and pc_end <= pc_start):
            raise ValueError("pc_start/pc_end must define a non-empty range or both be zero")
        flags = (SAMPLE_CONFIG_F_PC_FILTER if pc_start else 0) | (
            SAMPLE_CONFIG_F_FRAME_CAPTURE if frame_capture else 0
        )
        payload = struct.pack(
            "!QIIQQQII",
            handle,
            tid,
            0,
            period_ns,
            pc_start,
            pc_end,
            flags,
            0,
        )
        response = self._request(CMD_SW_SAMPLE_ADD, payload)
        if len(response) != 8:
            self._protocol_error("invalid SW_SAMPLE_ADD response size")
        sampler_handle = struct.unpack("!Q", response)[0]
        if sampler_handle == 0:
            self._protocol_error("invalid SW_SAMPLE_ADD response handle")
        return sampler_handle

    def enable_software_sampler(self, sampler_handle: int) -> None:
        self._software_sampler_control(CMD_SW_SAMPLE_ENABLE, sampler_handle)

    def disable_software_sampler(self, sampler_handle: int) -> None:
        self._software_sampler_control(CMD_SW_SAMPLE_DISABLE, sampler_handle)

    def clear_software_samplers(self, sampler_handle: int = 0) -> None:
        self._require_v2()
        self._validate_uint64(sampler_handle, "sampler_handle")
        response = self._request(CMD_SW_SAMPLE_CLEAR, struct.pack("!Q", sampler_handle))
        if response:
            self._protocol_error("SW_SAMPLE_CLEAR response must be empty")

    def get_software_samples(
        self,
        sampler_handle: int,
        *,
        after_sequence: int = 0,
        capacity: int = MAX_HITS,
        wait_ms: int = 0,
        frame_capture: bool = False,
    ) -> SoftwareSampleBatch:
        self._require_v2()
        self._validate_nonzero_uint64(sampler_handle, "sampler_handle")
        self._validate_uint64(after_sequence, "after_sequence")
        if not 1 <= capacity <= MAX_HITS:
            raise ValueError(f"capacity must be 1..{MAX_HITS}")
        if not 0 <= wait_ms <= MAX_WAIT_MS:
            raise ValueError(f"wait_ms must be 0..{MAX_WAIT_MS}")
        if not isinstance(frame_capture, bool):
            raise ValueError("frame_capture must be bool")
        request_flags = SAMPLE_GET_F_FRAME_RECORD if frame_capture else 0
        response = self._request(
            CMD_SW_SAMPLE_GET,
            struct.pack(
                "!QQHHI", sampler_handle, after_sequence, capacity, wait_ms, request_flags
            ),
        )
        return self._parse_software_samples(
            sampler_handle,
            after_sequence,
            capacity,
            response,
            frame_capture=frame_capture,
        )

    def add_ptrace_observer(
        self,
        target_handle: int | TargetHandle,
        *,
        tid: int = 0,
        configured_start: int = 0,
        configured_end: int = 0,
        trigger_start: int = 0,
        trigger_end: int = 0,
    ) -> int:
        self._require_v2()
        if not (self.info().capabilities & CAP_PTRACE_OBSERVER):
            raise MemBridgeError("daemon does not advertise ptrace HWBP observer")
        handle = self._target_handle_value(target_handle)
        if not 0 <= tid <= 0x7FFFFFFF:
            raise ValueError("tid must be zero or between 1 and INT32_MAX")
        for name, value in (
            ("configured_start", configured_start),
            ("configured_end", configured_end),
            ("trigger_start", trigger_start),
            ("trigger_end", trigger_end),
        ):
            self._validate_uint64(value, name)
        if bool(configured_start) != bool(configured_end) or (
            configured_start and configured_end <= configured_start
        ):
            raise ValueError("configured range must be non-empty or both values zero")
        if bool(trigger_start) != bool(trigger_end) or (
            trigger_start and trigger_end <= trigger_start
        ):
            raise ValueError("trigger range must be non-empty or both values zero")
        flags = OBSERVER_CONFIG_F_TID_FILTER if tid else 0
        if configured_start:
            flags |= OBSERVER_CONFIG_F_CONFIGURED_RANGE
        if trigger_start:
            flags |= OBSERVER_CONFIG_F_TRIGGER_RANGE
        response = self._request(
            CMD_OBSERVER_ADD,
            struct.pack(
                "!QII6Q",
                handle,
                tid,
                flags,
                configured_start,
                configured_end,
                trigger_start,
                trigger_end,
                0,
                0,
            ),
        )
        if len(response) != 8:
            self._protocol_error("invalid OBSERVER_ADD response size")
        observer_handle = struct.unpack("!Q", response)[0]
        if observer_handle == 0:
            self._protocol_error("invalid OBSERVER_ADD response handle")
        return observer_handle

    def enable_ptrace_observer(self, observer_handle: int) -> None:
        self._ptrace_observer_control(CMD_OBSERVER_ENABLE, observer_handle)

    def disable_ptrace_observer(self, observer_handle: int) -> None:
        self._ptrace_observer_control(CMD_OBSERVER_DISABLE, observer_handle)

    def clear_ptrace_observer(self, observer_handle: int = 0) -> None:
        self._require_v2()
        self._validate_uint64(observer_handle, "observer_handle")
        response = self._request(CMD_OBSERVER_CLEAR, struct.pack("!Q", observer_handle))
        if response:
            self._protocol_error("OBSERVER_CLEAR response must be empty")

    def get_ptrace_observer_records(
        self,
        observer_handle: int,
        *,
        after_sequence: int = 0,
        capacity: int = MAX_HITS,
        wait_ms: int = 0,
    ) -> PtraceObserverBatch:
        self._require_v2()
        self._validate_nonzero_uint64(observer_handle, "observer_handle")
        self._validate_uint64(after_sequence, "after_sequence")
        if not 1 <= capacity <= MAX_HITS:
            raise ValueError(f"capacity must be 1..{MAX_HITS}")
        if not 0 <= wait_ms <= MAX_WAIT_MS:
            raise ValueError(f"wait_ms must be 0..{MAX_WAIT_MS}")
        response = self._request(
            CMD_OBSERVER_GET,
            struct.pack(
                "!QQHHI", observer_handle, after_sequence, capacity, wait_ms, 0
            ),
        )
        return self._parse_ptrace_observer_records(
            observer_handle, after_sequence, capacity, response
        )

    def reset_session(self) -> None:
        self._require_v2()
        response = self._request(CMD_SESSION_RESET)
        if response:
            self._protocol_error("SESSION_RESET response must be empty")
        self._capture_breakpoints.clear()

    def _breakpoint_control(self, command: int, breakpoint_handle: int) -> None:
        self._require_v2()
        self._validate_nonzero_uint64(breakpoint_handle, "breakpoint_handle")
        response = self._request(command, struct.pack("!Q", breakpoint_handle))
        if response:
            self._protocol_error("HWBP control response must be empty")

    def _software_sampler_control(self, command: int, sampler_handle: int) -> None:
        self._require_v2()
        self._validate_nonzero_uint64(sampler_handle, "sampler_handle")
        response = self._request(command, struct.pack("!Q", sampler_handle))
        if response:
            self._protocol_error("software sampler control response must be empty")

    def _ptrace_observer_control(self, command: int, observer_handle: int) -> None:
        self._require_v2()
        self._validate_nonzero_uint64(observer_handle, "observer_handle")
        response = self._request(command, struct.pack("!Q", observer_handle))
        if response:
            self._protocol_error("ptrace observer control response must be empty")

    def _parse_batch_response(
        self, items: list[tuple[int, int]], response: bytes
    ) -> list[ReadResult]:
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

    def _parse_hit_response(
        self,
        breakpoint_handle: int,
        after_sequence: int,
        capacity: int,
        response: bytes,
    ) -> HwbpHitBatch:
        if len(response) < HIT_RESPONSE_HEADER.size:
            self._protocol_error("truncated HWBP_GET_HITS response")
        (
            response_handle,
            count,
            record_size,
            reserved,
            next_sequence,
            oldest_sequence,
            dropped,
        ) = HIT_RESPONSE_HEADER.unpack_from(response)
        if (
            response_handle != breakpoint_handle
            or count > capacity
            or record_size not in (HIT_RECORD_SIZE, HIT_CAPTURE_RECORD_SIZE)
            or reserved
            or len(response) != HIT_RESPONSE_HEADER.size + count * record_size
        ):
            self._protocol_error("invalid HWBP_GET_HITS response metadata")
        if record_size == HIT_CAPTURE_RECORD_SIZE:
            if capacity > HWBP_CAPTURE_MAX_HITS:
                self._protocol_error("capture hit capacity exceeds frame limit")
            capture_breakpoints = getattr(self, "_capture_breakpoints", None)
            if capture_breakpoints is None:
                capture_breakpoints = set()
                self._capture_breakpoints = capture_breakpoints
            capture_breakpoints.add(breakpoint_handle)
        hits: list[HwbpHit] = []
        previous_sequence = after_sequence
        offset = HIT_RESPONSE_HEADER.size
        for _ in range(count):
            fields = HIT_RECORD.unpack_from(response, offset)
            record = response[offset : offset + record_size]
            offset += record_size
            version = fields[0]
            sequence = fields[2]
            kind = fields[9]
            address = fields[4]
            length = fields[10]
            flags = fields[11]
            if (
                version
                != (HIT_CAPTURE_VERSION if record_size == HIT_CAPTURE_RECORD_SIZE else 1)
                or fields[1] == 0
                or sequence <= previous_sequence
                or fields[6] <= 0
                or fields[7] <= 0
                or flags & ~0x3
                or fields[-1]
            ):
                self._protocol_error("invalid HWBP hit record")
            try:
                self._validate_breakpoint(kind, address, length)
            except ValueError as exc:
                self._protocol_error(str(exc))
            captures = (
                self._parse_hwbp_captures(record)
                if record_size == HIT_CAPTURE_RECORD_SIZE
                else ()
            )
            hits.append(
                HwbpHit(
                    version=version,
                    breakpoint_id=fields[1],
                    sequence=sequence,
                    timestamp_ns=fields[3],
                    configured_address=address,
                    trigger_address=fields[5],
                    tgid=fields[6],
                    tid=fields[7],
                    cpu=fields[8],
                    breakpoint_type=kind,
                    length=length,
                    flags=flags,
                    registers=tuple(fields[12:43]),
                    sp=fields[43],
                    pc=fields[44],
                    pstate=fields[45],
                    orig_x0=fields[46],
                    syscallno=fields[47],
                    captures=captures,
                )
            )
            previous_sequence = sequence
        if hits and next_sequence != hits[-1].sequence:
            self._protocol_error("HWBP next sequence mismatch")
        return HwbpHitBatch(
            breakpoint_handle=response_handle,
            next_sequence=next_sequence,
            oldest_sequence=oldest_sequence,
            dropped=dropped,
            hits=tuple(hits),
        )

    def _parse_software_samples(
        self,
        sampler_handle: int,
        after_sequence: int,
        capacity: int,
        response: bytes,
        *,
        frame_capture: bool = False,
    ) -> SoftwareSampleBatch:
        record_struct = SAMPLE_RECORD_FRAME if frame_capture else SAMPLE_RECORD
        record_size_expected = (
            SAMPLE_RECORD_FRAME_SIZE if frame_capture else SAMPLE_RECORD_SIZE
        )
        record_version_expected = (
            SAMPLE_RECORD_FRAME_VERSION if frame_capture else SAMPLE_RECORD_VERSION
        )
        if len(response) < HIT_RESPONSE_HEADER.size:
            self._protocol_error("truncated SW_SAMPLE_GET response")
        (
            response_handle,
            count,
            record_size,
            reserved,
            next_sequence,
            oldest_sequence,
            dropped,
        ) = HIT_RESPONSE_HEADER.unpack_from(response)
        if (
            response_handle != sampler_handle
            or count > capacity
            or record_size != record_size_expected
            or reserved
            or len(response) != HIT_RESPONSE_HEADER.size + count * record_size
        ):
            self._protocol_error("invalid SW_SAMPLE_GET response metadata")
        samples: list[SoftwareSample] = []
        previous_sequence = after_sequence
        offset = HIT_RESPONSE_HEADER.size
        for _ in range(count):
            fields = record_struct.unpack_from(response, offset)
            offset += record_size_expected
            version = fields[0]
            sequence = fields[2]
            flags = fields[7]
            allowed_flags = SAMPLE_F_USER_MODE | SAMPLE_F_PC_FILTER_MATCH
            if frame_capture:
                allowed_flags |= SAMPLE_F_FRAME_ATTEMPTED | SAMPLE_F_FRAME_CAPTURED
            if (
                version != record_version_expected
                or fields[1] == 0
                or sequence <= previous_sequence
                or fields[4] <= 0
                or fields[5] <= 0
                or not (flags & SAMPLE_F_USER_MODE)
                or flags & ~allowed_flags
                or fields[44 if frame_capture else -1]
            ):
                self._protocol_error("invalid software sample record")
            frame_data = b""
            frame_status = 0
            frame_size = 0
            if frame_capture:
                frame_data = fields[45]
                frame_status = fields[46]
                frame_size = fields[47]
                if not (flags & SAMPLE_F_FRAME_ATTEMPTED):
                    self._protocol_error("frame sample has no capture attempt")
                if flags & SAMPLE_F_FRAME_CAPTURED:
                    if frame_status != SAMPLE_FRAME_SIZE or frame_size != SAMPLE_FRAME_SIZE:
                        self._protocol_error("invalid captured frame sample")
                elif (
                    frame_status >= 0
                    or frame_size != 0
                    or frame_data != b"\x00" * SAMPLE_FRAME_SIZE
                ):
                    self._protocol_error("invalid failed frame sample")
            samples.append(
                SoftwareSample(
                    version=version,
                    sampler_id=fields[1],
                    sequence=sequence,
                    timestamp_ns=fields[3],
                    tgid=fields[4],
                    tid=fields[5],
                    cpu=fields[6],
                    flags=flags,
                    registers=tuple(fields[8:39]),
                    sp=fields[39],
                    pc=fields[40],
                    pstate=fields[41],
                    orig_x0=fields[42],
                    syscallno=fields[43],
                    frame_data=frame_data,
                    frame_status=frame_status,
                    frame_size=frame_size,
                )
            )
            previous_sequence = sequence
        if samples and next_sequence != samples[-1].sequence:
            self._protocol_error("software sample next sequence mismatch")
        return SoftwareSampleBatch(
            sampler_handle=response_handle,
            next_sequence=next_sequence,
            oldest_sequence=oldest_sequence,
            dropped=dropped,
            samples=tuple(samples),
        )

    def _parse_ptrace_observer_records(
        self,
        observer_handle: int,
        after_sequence: int,
        capacity: int,
        response: bytes,
    ) -> PtraceObserverBatch:
        if len(response) < HIT_RESPONSE_HEADER.size:
            self._protocol_error("truncated OBSERVER_GET response")
        (
            response_handle,
            count,
            record_size,
            reserved,
            next_sequence,
            oldest_sequence,
            dropped,
        ) = HIT_RESPONSE_HEADER.unpack_from(response)
        if (
            response_handle != observer_handle
            or count > capacity
            or record_size != OBSERVER_RECORD_SIZE
            or reserved
            or len(response) != HIT_RESPONSE_HEADER.size + count * record_size
        ):
            self._protocol_error("invalid OBSERVER_GET response metadata")
        records: list[PtraceObserverRecord] = []
        previous_sequence = after_sequence
        offset = HIT_RESPONSE_HEADER.size
        for _ in range(count):
            fields = OBSERVER_RECORD.unpack_from(response, offset)
            offset += OBSERVER_RECORD_SIZE
            flags = fields[1]
            sequence = fields[2]
            x2_status = fields[14]
            x2_data = fields[53]
            if (
                fields[0] != OBSERVER_RECORD_VERSION
                or sequence <= previous_sequence
                or fields[6] <= 0
                or fields[7] <= 0
                or not (flags & OBSERVER_F_USER_MODE)
                or flags & ~(OBSERVER_F_USER_MODE | OBSERVER_F_X2_CAPTURED)
                or fields[9] not in (1, 2, 3, 4)
                or fields[10] not in (1, 2, 4, 8)
                or fields[11]
                or fields[12] == 0
                or fields[13] != fields[18]
                or fields[15] != OBSERVER_X2_SIZE
                or fields[48] == 0
                or fields[52]
                or fields[54]
            ):
                self._protocol_error("invalid ptrace observer record")
            if x2_status == OBSERVER_X2_SIZE:
                if not (flags & OBSERVER_F_X2_CAPTURED):
                    self._protocol_error("observer record lacks x2 captured flag")
            elif (
                x2_status != -errno.EFAULT
                or flags & OBSERVER_F_X2_CAPTURED
                or x2_data != b"\x00" * OBSERVER_X2_SIZE
            ):
                self._protocol_error("invalid observer x2 capture status")
            records.append(
                PtraceObserverRecord(
                    version=fields[0],
                    flags=flags,
                    sequence=sequence,
                    timestamp_ns=fields[3],
                    configured_address=fields[4],
                    trigger_address=fields[5],
                    tgid=fields[6],
                    tid=fields[7],
                    cpu=fields[8],
                    breakpoint_type=fields[9],
                    length=fields[10],
                    starttime=fields[12],
                    x2_address=fields[13],
                    x2_status=x2_status,
                    registers=tuple(fields[16:47]),
                    sp=fields[47],
                    pc=fields[48],
                    pstate=fields[49],
                    orig_x0=fields[50],
                    syscallno=fields[51],
                    x2_data=x2_data,
                )
            )
            previous_sequence = sequence
        if records and next_sequence != records[-1].sequence:
            self._protocol_error("observer next sequence mismatch")
        return PtraceObserverBatch(
            observer_handle=response_handle,
            next_sequence=next_sequence,
            oldest_sequence=oldest_sequence,
            dropped=dropped,
            records=tuple(records),
        )

    def _parse_hwbp_captures(
        self, record: bytes
    ) -> tuple[HwbpMemoryResult, ...]:
        capture_version, count, flags, data_size, reserved = (
            HIT_CAPTURE_HEADER.unpack_from(record, HIT_RECORD_SIZE)
        )
        if (
            capture_version != HWBP_CAPTURE_VERSION
            or not 1 <= count <= HWBP_CAPTURE_MAX_ITEMS
            or flags
            or not 1 <= data_size <= HWBP_CAPTURE_DATA_MAX
            or reserved
        ):
            self._protocol_error("invalid HWBP capture metadata")
        results: list[HwbpMemoryResult] = []
        packed_size = 0
        result_base = HIT_RECORD_SIZE + HIT_CAPTURE_HEADER.size
        data_base = result_base + HWBP_CAPTURE_MAX_ITEMS * HIT_CAPTURE_RESULT.size
        for index in range(count):
            address, requested, status, data_offset, result_size = (
                HIT_CAPTURE_RESULT.unpack_from(
                    record, result_base + index * HIT_CAPTURE_RESULT.size
                )
            )
            if (
                not 1 <= requested <= HWBP_CAPTURE_ITEM_MAX
                or data_offset != packed_size
                or packed_size > data_size - requested
            ):
                self._protocol_error("invalid HWBP capture result metadata")
            raw = record[data_base + data_offset : data_base + data_offset + requested]
            if status < 0:
                if status < -MAX_ERRNO or result_size or any(raw):
                    self._protocol_error("invalid failed HWBP capture result")
                data = b""
            elif address == 0 or status != requested or result_size != requested:
                self._protocol_error("invalid successful HWBP capture result")
            else:
                data = raw
            results.append(
                HwbpMemoryResult(address, requested, status, result_size, data)
            )
            packed_size += requested
        result_padding = record[
            result_base + count * HIT_CAPTURE_RESULT.size : data_base
        ]
        data_padding = record[data_base + data_size :]
        if packed_size != data_size or any(result_padding) or any(data_padding):
            self._protocol_error("nonzero HWBP capture padding")
        return tuple(results)

    @staticmethod
    def _encode_hwbp_captures(
        captures: tuple[HwbpMemoryCapture, ...],
    ) -> tuple[bytes, int]:
        if not 1 <= len(captures) <= HWBP_CAPTURE_MAX_ITEMS:
            raise ValueError(
                f"capture descriptor count must be 1..{HWBP_CAPTURE_MAX_ITEMS}"
            )
        encoded = bytearray()
        data_size = 0
        for index, capture in enumerate(captures):
            if not isinstance(capture, HwbpMemoryCapture):
                raise TypeError(
                    f"capture descriptor {index} must be HwbpMemoryCapture"
                )
            if not 1 <= capture.size <= HWBP_CAPTURE_ITEM_MAX:
                raise ValueError(
                    f"capture descriptor {index} size must be 1..{HWBP_CAPTURE_ITEM_MAX}"
                )
            if data_size > HWBP_CAPTURE_DATA_MAX - capture.size:
                raise ValueError(
                    f"total capture size must be <= {HWBP_CAPTURE_DATA_MAX}"
                )
            if capture.mode == HWBP_CAPTURE_ABSOLUTE:
                if (
                    capture.register_index != 0
                    or capture.address <= 0
                    or capture.address > 0xFFFFFFFFFFFFFFFF - capture.size
                    or capture.offset != 0
                ):
                    raise ValueError(f"invalid absolute capture descriptor {index}")
            elif capture.mode == HWBP_CAPTURE_REGISTER:
                if (
                    not 0 <= capture.register_index <= HWBP_CAPTURE_REG_PC
                    or capture.address != 0
                    or not -(1 << 63) <= capture.offset < (1 << 63)
                ):
                    raise ValueError(f"invalid register capture descriptor {index}")
            else:
                raise ValueError(f"invalid capture mode in descriptor {index}")
            encoded.extend(
                HWBP_CAPTURE_DESCRIPTOR.pack(
                    capture.mode,
                    capture.register_index,
                    capture.size,
                    0,
                    capture.address,
                    capture.offset,
                )
            )
            data_size += capture.size
        return bytes(encoded), data_size

    @staticmethod
    def _validate_read_items(items: list[tuple[int, int]]) -> None:
        if not 1 <= len(items) <= MAX_BATCH:
            raise ValueError(f"request count must be 1..{MAX_BATCH}")
        for address, size in items:
            if not 0 <= address <= 0xFFFFFFFFFFFFFFFF:
                raise ValueError(f"invalid address: {address}")
            if not 1 <= size <= MAX_READ_SIZE:
                raise ValueError(f"size for 0x{address:x} must be 1..{MAX_READ_SIZE}")

    @staticmethod
    def _breakpoint_type_value(
        breakpoint_type: BreakpointType | int | str,
    ) -> int:
        if isinstance(breakpoint_type, str):
            values = {
                "r": BreakpointType.READ,
                "w": BreakpointType.WRITE,
                "rw": BreakpointType.READ_WRITE,
                "x": BreakpointType.EXECUTE,
            }
            try:
                return int(values[breakpoint_type.lower()])
            except KeyError as exc:
                raise ValueError("breakpoint type must be r, w, rw, or x") from exc
        try:
            return int(BreakpointType(breakpoint_type))
        except (TypeError, ValueError) as exc:
            raise ValueError("invalid breakpoint type") from exc

    @staticmethod
    def _validate_breakpoint(kind: int, address: int, length: int) -> None:
        if not isinstance(address, int) or not 1 <= address <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError("breakpoint address must be a nonzero uint64")
        if kind == BreakpointType.EXECUTE:
            if length != 4 or address % 4:
                raise ValueError("execute breakpoints require aligned length 4")
            if address > 0xFFFFFFFFFFFFFFFF - length:
                raise ValueError("breakpoint address range overflows uint64")
            return
        if kind not in (
            BreakpointType.READ,
            BreakpointType.WRITE,
            BreakpointType.READ_WRITE,
        ) or length not in (1, 2, 4, 8):
            raise ValueError("invalid data breakpoint type or length")
        if address > 0xFFFFFFFFFFFFFFFF - length:
            raise ValueError("breakpoint address range overflows uint64")
        if address % 8 + length > 8:
            raise ValueError("data breakpoint crosses an aligned 8-byte block")

    @staticmethod
    def _validate_uint64(value: int, name: str) -> None:
        if not isinstance(value, int) or not 0 <= value <= 0xFFFFFFFFFFFFFFFF:
            raise ValueError(f"{name} must fit in uint64")

    @classmethod
    def _validate_nonzero_uint64(cls, value: int, name: str) -> None:
        cls._validate_uint64(value, name)
        if value == 0:
            raise ValueError(f"{name} must be nonzero")

    @classmethod
    def _target_handle_value(cls, target_handle: int | TargetHandle) -> int:
        value = target_handle.handle if isinstance(target_handle, TargetHandle) else target_handle
        cls._validate_nonzero_uint64(value, "target_handle")
        return value

    @staticmethod
    def _process_name_payload(name: str) -> bytes:
        if not isinstance(name, str) or "\x00" in name:
            raise ValueError("process name must be a NUL-free string")
        encoded = name.encode("utf-8")
        if not 1 <= len(encoded) < PROCESS_NAME_SIZE:
            raise ValueError(f"process name must encode to 1..{PROCESS_NAME_SIZE - 1} bytes")
        return encoded + b"\x00" * (PROCESS_NAME_SIZE - len(encoded))

    def _require_v2(self) -> None:
        if self._protocol_version != PROTOCOL_VERSION_V2:
            raise MemBridgeError("operation requires protocol version 2")

    def _protocol_error(self, message: str) -> None:
        self.close()
        raise MemBridgeError(message)


class TargetContext:
    def __init__(
        self, client: MemBridgeClient, pid: int, expected_starttime: int
    ) -> None:
        self._client = client
        self._pid = pid
        self._expected_starttime = expected_starttime
        self._target: TargetHandle | None = None

    def __enter__(self) -> TargetContext:
        if self._target is not None:
            raise MemBridgeError("target context is already open")
        self._target = self._client.open_target(
            self._pid, expected_starttime=self._expected_starttime
        )
        return self

    def __exit__(self, *exc_info: object) -> None:
        if exc_info[0] is None:
            self.close()
            return
        try:
            self.close()
        except (OSError, MemBridgeError):
            self._client.close()

    @property
    def handle(self) -> int:
        if self._target is None:
            raise MemBridgeError("target context is not open")
        return self._target.handle

    @property
    def starttime(self) -> int:
        if self._target is None:
            raise MemBridgeError("target context is not open")
        return self._target.starttime

    def close(self) -> None:
        target = self._target
        if target is not None:
            self._target = None
            self._client.close_target(target)

    def batch_read(
        self,
        requests: Iterable[tuple[int, int]],
        *,
        read_mode: int = READ_MODE_ACCESS_REMOTE_VM,
    ) -> list[ReadResult]:
        return self._client.batch_read_handle(
            self.handle, requests, read_mode=read_mode
        )

    def maps(
        self,
        *,
        after_start: int = 0,
        capacity: int = MAX_DISCOVERED_MAPS,
    ) -> MemoryMapPage:
        return self._client.target_maps(
            self.handle, after_start=after_start, capacity=capacity
        )

    def add_breakpoint(
        self,
        tid: int,
        address: int,
        breakpoint_type: BreakpointType | int | str,
        length: int,
        *,
        captures: Iterable[HwbpMemoryCapture] | None = None,
    ) -> int:
        return self._client.add_breakpoint(
            self.handle,
            tid,
            address,
            breakpoint_type,
            length,
            captures=captures,
        )

    def add_software_sampler(
        self,
        tid: int,
        *,
        period_ns: int = 500_000,
        pc_start: int = 0,
        pc_end: int = 0,
        frame_capture: bool = False,
    ) -> int:
        return self._client.add_software_sampler(
            self.handle,
            tid,
            period_ns=period_ns,
            pc_start=pc_start,
            pc_end=pc_end,
            frame_capture=frame_capture,
        )

    def add_ptrace_observer(
        self,
        *,
        tid: int = 0,
        configured_start: int = 0,
        configured_end: int = 0,
        trigger_start: int = 0,
        trigger_end: int = 0,
    ) -> int:
        return self._client.add_ptrace_observer(
            self.handle,
            tid=tid,
            configured_start=configured_start,
            configured_end=configured_end,
            trigger_start=trigger_start,
            trigger_end=trigger_end,
        )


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
    parser.add_argument("--source-address", type=_validate_source_ipv4, metavar="IPv4")
    parser.add_argument(
        "--protocol-version",
        type=int,
        choices=(PROTOCOL_VERSION, PROTOCOL_VERSION_V2),
        default=PROTOCOL_VERSION,
    )
    credentials = parser.add_mutually_exclusive_group(required=True)
    credentials.add_argument("--token-file", type=Path)
    credentials.add_argument("--credential-store", type=Path)
    parser.add_argument("--tls-ca", type=Path)
    parser.add_argument("--tls-cert", type=Path)
    parser.add_argument("--tls-key", type=Path)
    parser.add_argument("--server-name")
    parser.add_argument("--allow-plaintext-loopback", action="store_true")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("ping")
    commands.add_parser("info")
    process_find_parser = commands.add_parser("process-find")
    process_find_parser.add_argument("name")
    scan_parser = commands.add_parser("process-scan")
    scan_parser.add_argument("pattern")
    scan_parser.add_argument("--ignore-case", action="store_true", default=False)
    game_scan_parser = commands.add_parser("game-scan")
    game_scan_parser.add_argument(
        "patterns", nargs="*", default=None,
        help="Custom patterns (default: built-in whitelist)",
    )
    game_scan_parser.add_argument("--lib", default="libUE4.so", help="Library to resolve base")
    game_scan_parser.add_argument("--ignore-case", action="store_true", default=True)
    maps_parser = commands.add_parser("maps")
    maps_parser.add_argument("pid", type=int)
    maps_parser.add_argument("--after-start", type=lambda value: int(value, 0), default=0)
    maps_parser.add_argument("--capacity", type=int, default=MAX_DISCOVERED_MAPS)
    read_parser = commands.add_parser("read")
    read_parser.add_argument("pid", type=int)
    read_parser.add_argument("file", type=Path, nargs="?")
    args = parser.parse_args(argv)

    tls_values = (args.tls_ca, args.tls_cert, args.tls_key, args.server_name)
    if args.credential_store is not None:
        if any(value is not None for value in tls_values) or args.allow_plaintext_loopback:
            parser.error("--credential-store cannot be combined with TLS file arguments or plaintext")
        return args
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
        tls_context = None
        server_name = args.server_name
        if args.credential_store is not None:
            credentials = load_credential_store(args.credential_store)
            token = credentials.token
            server_name = credentials.server_name
            tls_context = create_tls_context_pem(
                credentials, protocol_version=args.protocol_version
            )
        else:
            token = load_token(args.token_file)
        if args.tls_ca is not None:
            tls_context = create_tls_context(
                args.tls_ca,
                args.tls_cert,
                args.tls_key,
                protocol_version=args.protocol_version,
            )
        with MemBridgeClient(
            args.host,
            token,
            port=args.port,
            timeout=args.timeout,
            tls_context=tls_context,
            server_name=server_name,
            allow_plaintext_loopback=args.allow_plaintext_loopback,
            protocol_version=args.protocol_version,
            source_address=args.source_address,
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
            elif args.command == "process-find":
                for identity in client.find_processes(args.name):
                    print(
                        f"pid={identity.pid} starttime={identity.starttime} "
                        f"name={identity.name}"
                    )
            elif args.command == "process-scan":
                for hit in client.scan_processes(
                    args.pattern, ignore_case=args.ignore_case
                ):
                    print(
                        f"pid={hit.pid} starttime={hit.starttime} "
                        f"comm={hit.comm} cmdline={hit.cmdline}"
                    )
            elif args.command == "game-scan":
                patterns = args.patterns if args.patterns else None
                for info in client.find_game_processes(
                    patterns, lib_name=args.lib, ignore_case=args.ignore_case
                ):
                    base_str = (
                        f"0x{info.libue4_base:x}" if info.libue4_base else "n/a"
                    )
                    print(
                        f"pid={info.pid} starttime={info.starttime} "
                        f"comm={info.comm} cmdline={info.cmdline} "
                        f"{args.lib}={base_str}"
                    )
            elif args.command == "maps":
                after_start = args.after_start
                with client.target(args.pid) as target:
                    while True:
                        page = target.maps(
                            after_start=after_start, capacity=args.capacity
                        )
                        for mapping in page.mappings:
                            permissions = "".join(
                                (
                                    "r" if mapping.flags & 0x1 else "-",
                                    "w" if mapping.flags & 0x2 else "-",
                                    "x" if mapping.flags & 0x4 else "-",
                                    "s" if mapping.flags & 0x8 else "p",
                                )
                            )
                            name = mapping.name or "-"
                            print(
                                f"0x{mapping.start:x}-0x{mapping.end:x} "
                                f"{permissions} offset=0x{mapping.file_offset:x} "
                                f"name={name}"
                            )
                        if not page.more:
                            break
                        after_start = page.next_after_start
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
