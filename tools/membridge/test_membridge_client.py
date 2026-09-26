from __future__ import annotations

import base64
import errno
import json
import socket
import ssl
import struct
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

from membridge_client import (
    ALPN_PROTOCOL,
    ALPN_PROTOCOL_V2,
    CAP_PROCESS_SCAN,
    CAP_READ_DISCOVERY,
    CAP_SNAPSHOT_STREAM,
    CAP_HWBP_HIT_MEMORY,
    CAP_SW_SAMPLING,
    CAP_TARGET_SCAN_MASKED_LE32,
    CAP_PTRACE_OBSERVER,
    CMD_AUTH,
    CMD_BATCH_READ,
    CMD_HWBP_ADD,
    CMD_HWBP_ADD_CAPTURE,
    CMD_HWBP_CLEAR,
    CMD_HWBP_DISABLE,
    CMD_HWBP_ENABLE,
    CMD_HWBP_GET_HITS,
    CMD_SW_SAMPLE_ADD,
    CMD_SW_SAMPLE_CLEAR,
    CMD_SW_SAMPLE_DISABLE,
    CMD_SW_SAMPLE_ENABLE,
    CMD_SW_SAMPLE_GET,
    CMD_OBSERVER_ADD,
    CMD_OBSERVER_CLEAR,
    CMD_OBSERVER_DISABLE,
    CMD_OBSERVER_ENABLE,
    CMD_INFO,
    CMD_PING,
    CMD_PROCESS_FIND,
    CMD_PROCESS_SCAN,
    CMD_SESSION_RESET,
    CMD_SNAPSHOT_READ,
    CMD_SNAPSHOT_UNSUBSCRIBE,
    CMD_TARGET_BATCH_READ,
    CMD_TARGET_CLOSE,
    CMD_TARGET_MAPS,
    CMD_TARGET_OPEN,
    CMD_TARGET_SCAN_MASKED_LE32,
    DEFAULT_PORT,
    DEFAULT_TIMEOUT,
    HEADER,
    HIT_RECORD,
    HIT_CAPTURE_HEADER,
    HIT_CAPTURE_RECORD_SIZE,
    HIT_CAPTURE_RESULT,
    HIT_CAPTURE_VERSION,
    HIT_RECORD_SIZE,
    HIT_RESPONSE_HEADER,
    SAMPLE_F_PC_FILTER_MATCH,
    SAMPLE_F_USER_MODE,
    SAMPLE_F_FRAME_ATTEMPTED,
    SAMPLE_F_FRAME_CAPTURED,
    SAMPLE_FRAME_SIZE,
    SAMPLE_RECORD,
    SAMPLE_RECORD_SIZE,
    SAMPLE_RECORD_FRAME,
    SAMPLE_RECORD_FRAME_SIZE,
    SAMPLE_RECORD_FRAME_VERSION,
    OBSERVER_F_USER_MODE,
    OBSERVER_F_X2_CAPTURED,
    OBSERVER_RECORD,
    OBSERVER_RECORD_SIZE,
    MAGIC,
    MAX_BREAKPOINTS,
    MAX_DISCOVERED_MAPS,
    MAX_HITS,
    MAX_TARGETS,
    MAX_WAIT_MS,
    PROTOCOL_V2_CAPABILITIES,
    PROTOCOL_VERSION,
    PROTOCOL_VERSION_V2,
    SESSION_LEASE_MS,
    BreakpointType,
    HwbpMemoryCapture,
    MemBridgeError,
    MemBridgeClient,
    MemBridgeRemoteError,
    BridgeInfo,
    ReadResult,
    StoredCredentials,
    TargetHandle,
    _parse_credential_payload,
    create_tls_context_pem,
    create_tls_context,
    load_token,
    parse_args,
)


class FakeServer:
    def __init__(self, token: bytes) -> None:
        self.token = token
        self.listener = socket.socket()
        self.listener.bind(("127.0.0.1", 0))
        self.listener.listen(1)
        self.port = self.listener.getsockname()[1]
        self.error: BaseException | None = None
        self.thread = threading.Thread(target=self._run, daemon=True)

    def __enter__(self) -> FakeServer:
        self.thread.start()
        return self

    def __exit__(self, *exc_info: object) -> None:
        self.thread.join(timeout=2)
        self.listener.close()
        if self.error:
            raise self.error

    @staticmethod
    def _recv_exact(sock: socket.socket, size: int) -> bytes:
        data = bytearray()
        while len(data) < size:
            chunk = sock.recv(size - len(data))
            if not chunk:
                raise ConnectionError("client closed")
            data.extend(chunk)
        return bytes(data)

    def _respond(
        self, sock: socket.socket, command: int, request_id: int, payload: bytes
    ) -> None:
        sock.sendall(
            HEADER.pack(
                MAGIC,
                PROTOCOL_VERSION,
                command,
                request_id,
                len(payload),
                0,
            )
            + payload
        )

    def _run(self) -> None:
        try:
            client, _ = self.listener.accept()
            with client:
                for expected_command in (CMD_AUTH, CMD_INFO, CMD_PING, CMD_BATCH_READ):
                    header = self._recv_exact(client, HEADER.size)
                    magic, version, command, request_id, size, status = HEADER.unpack(
                        header
                    )
                    payload = self._recv_exact(client, size) if size else b""
                    self.assert_frame(
                        magic, version, command, status, expected_command
                    )
                    if command == CMD_AUTH:
                        if payload != self.token:
                            raise AssertionError("wrong token")
                        response = b""
                    elif command == CMD_INFO:
                        response = struct.pack("!HHIHHHH", 1, 1, 7, 128, 256, 27183, 0)
                    elif command == CMD_PING:
                        response = payload
                    else:
                        pid, count, reserved = struct.unpack_from("!IHH", payload)
                        if pid != 123 or count != 1 or reserved:
                            raise AssertionError("bad batch request")
                        response = struct.pack("!HHiHH", 1, 0, 4, 4, 0) + b"\x7fELF"
                    self._respond(client, command, request_id, response)
        except BaseException as exc:
            self.error = exc

    @staticmethod
    def assert_frame(
        magic: bytes,
        version: int,
        command: int,
        status: int,
        expected_command: int,
    ) -> None:
        if (
            magic != MAGIC
            or version != PROTOCOL_VERSION
            or command != expected_command
            or status
        ):
            raise AssertionError("invalid request frame")


class FakeV2Server(FakeServer):
    TARGET_HANDLE = 0x100000001
    BREAKPOINT_HANDLE = 0x200000003
    STARTTIME = 987654321

    def _respond(
        self,
        sock: socket.socket,
        command: int,
        request_id: int,
        payload: bytes,
    ) -> None:
        sock.sendall(
            HEADER.pack(
                MAGIC,
                PROTOCOL_VERSION_V2,
                command,
                request_id,
                len(payload),
                0,
            )
            + payload
        )

    def _run(self) -> None:
        commands = (
            CMD_AUTH,
            CMD_INFO,
            CMD_PROCESS_FIND,
            CMD_TARGET_OPEN,
            CMD_TARGET_BATCH_READ,
            CMD_TARGET_CLOSE,
            CMD_TARGET_OPEN,
            CMD_TARGET_MAPS,
            CMD_TARGET_MAPS,
            CMD_HWBP_ADD,
            CMD_HWBP_ENABLE,
            CMD_HWBP_DISABLE,
            CMD_HWBP_GET_HITS,
            CMD_HWBP_CLEAR,
            CMD_TARGET_CLOSE,
            CMD_SESSION_RESET,
        )
        try:
            client, _ = self.listener.accept()
            with client:
                for expected_command in commands:
                    header = self._recv_exact(client, HEADER.size)
                    magic, version, command, request_id, size, status = HEADER.unpack(
                        header
                    )
                    payload = self._recv_exact(client, size) if size else b""
                    if (
                        magic != MAGIC
                        or version != PROTOCOL_VERSION_V2
                        or command != expected_command
                        or status
                    ):
                        raise AssertionError("invalid protocol v2 request frame")
                    response = self._handle_command(command, payload)
                    self._respond(client, command, request_id, response)
        except BaseException as exc:
            self.error = exc

    def _handle_command(self, command: int, payload: bytes) -> bytes:
        if command == CMD_AUTH:
            if payload != self.token:
                raise AssertionError("wrong token")
            return b""
        if command == CMD_INFO:
            return struct.pack(
                "!HHI10HI",
                3,
                PROTOCOL_VERSION_V2,
                PROTOCOL_V2_CAPABILITIES | CAP_READ_DISCOVERY | (1 << 31),
                128,
                256,
                0,
                MAX_TARGETS,
                MAX_BREAKPOINTS,
                MAX_HITS,
                HIT_RECORD_SIZE,
                SESSION_LEASE_MS,
                MAX_WAIT_MS,
                0,
                0,
            )
        if command == CMD_PROCESS_FIND:
            if payload != b"target".ljust(16, b"\x00"):
                raise AssertionError("bad PROCESS_FIND request")
            return struct.pack(
                "!HHIIQ16s",
                1,
                0,
                123,
                0,
                self.STARTTIME,
                b"target".ljust(16, b"\x00"),
            )
        if command == CMD_TARGET_OPEN:
            pid, flags, expected_starttime = struct.unpack("!IIQ", payload)
            if pid != 123 or flags or expected_starttime:
                raise AssertionError("bad TARGET_OPEN request")
            return struct.pack("!QQ", self.TARGET_HANDLE, self.STARTTIME)
        if command == CMD_TARGET_MAPS:
            target_handle, after_start, capacity, reserved16, reserved32 = struct.unpack(
                "!QQHHI", payload
            )
            if (
                target_handle != self.TARGET_HANDLE
                or capacity != 1
                or reserved16
                or reserved32
            ):
                raise AssertionError("bad TARGET_MAPS request")
            if after_start == 0:
                record = struct.pack(
                    "!QQQIHH64s",
                    0x400000,
                    0x401000,
                    0,
                    0x15,
                    len(b"base.apk"),
                    0,
                    b"base.apk".ljust(64, b"\x00"),
                )
                return struct.pack("!QHHI", 0x400000, 1, 96, 1) + record
            if after_start == 0x400000:
                record = struct.pack(
                    "!QQQIHH64s",
                    0x700000,
                    0x701000,
                    0,
                    0x3,
                    0,
                    0,
                    b"\x00" * 64,
                )
                return struct.pack("!QHHI", 0, 1, 96, 0) + record
            raise AssertionError("bad TARGET_MAPS cursor")
        if command == CMD_TARGET_BATCH_READ:
            target_handle, count, flags, reserved = struct.unpack_from(
                "!QHHI", payload
            )
            if target_handle != self.TARGET_HANDLE or count != 1 or flags or reserved:
                raise AssertionError("bad TARGET_BATCH_READ request")
            address, size, item_reserved = struct.unpack_from("!QHH", payload, 16)
            if address != 0x400000 or size != 4 or item_reserved:
                raise AssertionError("bad TARGET_BATCH_READ item")
            return struct.pack("!HHiHH", 1, 0, 4, 4, 0) + b"\x7fELF"
        if command == CMD_TARGET_CLOSE:
            if struct.unpack("!Q", payload)[0] != self.TARGET_HANDLE:
                raise AssertionError("bad TARGET_CLOSE handle")
            return b""
        if command == CMD_HWBP_ADD:
            target, tid, kind, address, length, flags = struct.unpack(
                "!QIIQII", payload
            )
            if (
                target != self.TARGET_HANDLE
                or tid != 123
                or kind != BreakpointType.WRITE
                or address != 0x400000
                or length != 8
                or flags
            ):
                raise AssertionError("bad HWBP_ADD request")
            return struct.pack("!Q", self.BREAKPOINT_HANDLE)
        if command in (CMD_HWBP_ENABLE, CMD_HWBP_DISABLE):
            if struct.unpack("!Q", payload)[0] != self.BREAKPOINT_HANDLE:
                raise AssertionError("bad HWBP control handle")
            return b""
        if command == CMD_HWBP_GET_HITS:
            handle, after_sequence, capacity, wait_ms, flags = struct.unpack(
                "!QQHHI", payload
            )
            if (
                handle != self.BREAKPOINT_HANDLE
                or after_sequence != 7
                or capacity != 1
                or wait_ms != 100
                or flags
            ):
                raise AssertionError("bad HWBP_GET_HITS request")
            record = HIT_RECORD.pack(
                1,
                3,
                8,
                123456789,
                0x400000,
                0x400000,
                123,
                123,
                2,
                BreakpointType.WRITE,
                8,
                3,
                *range(31),
                0x70000000,
                0x400100,
                0,
                9,
                -1,
                0,
            )
            return HIT_RESPONSE_HEADER.pack(
                self.BREAKPOINT_HANDLE,
                1,
                HIT_RECORD_SIZE,
                0,
                8,
                8,
                0,
            ) + record
        if command == CMD_HWBP_CLEAR:
            if struct.unpack("!Q", payload)[0] != self.BREAKPOINT_HANDLE:
                raise AssertionError("bad HWBP_CLEAR handle")
            return b""
        if command == CMD_SESSION_RESET:
            if payload:
                raise AssertionError("SESSION_RESET payload is not empty")
            return b""
        raise AssertionError(f"unexpected command {command}")

class MemBridgeClientTest(unittest.TestCase):
    def test_target_scan_masked_le32_request_and_response(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.close = lambda: None
        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_TARGET_SCAN_MASKED_LE32,
            128,
            256,
            0,
        )
        requests = []

        def request(command, payload=b""):
            requests.append((command, payload))
            return struct.pack("!HHIQQ", 2, 8, 1, 0x400100, 0x400200)

        client._request = request
        result = client.target_scan_masked_le32(
            0x11,
            0x400000,
            0x401000,
            0xFC000000,
            0x94000000,
            max_results=32,
        )
        self.assertEqual(requests[0][0], CMD_TARGET_SCAN_MASKED_LE32)
        self.assertEqual(
            struct.unpack("!QQQIIHHI", requests[0][1]),
            (
                0x11,
                0x400000,
                0x401000,
                0xFC000000,
                0x94000000,
                32,
                3,
                0,
            ),
        )
        self.assertEqual(result.addresses, (0x400100, 0x400200))
        self.assertTrue(result.truncated)

    def test_target_scan_masked_le32_rejects_capability_and_bad_response(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.close = lambda: None
        client.info = lambda: BridgeInfo(3, 2, PROTOCOL_V2_CAPABILITIES, 128, 256, 0)
        client._request = lambda *_args, **_kwargs: b""
        with self.assertRaises(MemBridgeError):
            client.target_scan_masked_le32(1, 0x400000, 0x401000, 0, 0)

        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_TARGET_SCAN_MASKED_LE32,
            128,
            256,
            0,
        )
        client._request = lambda *_args, **_kwargs: struct.pack(
            "!HHIQQ", 2, 8, 0, 0x400200, 0x400100
        )
        with self.assertRaises(MemBridgeError):
            client.target_scan_masked_le32(1, 0x400000, 0x401000, 0, 0)

    def test_ptrace_observer_requests_and_record_layout(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.close = lambda: None
        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_PTRACE_OBSERVER,
            128,
            256,
            0,
        )
        requests = []

        def request(command, payload=b""):
            requests.append((command, payload))
            return struct.pack("!Q", 0x77) if command == CMD_OBSERVER_ADD else b""

        client._request = request
        handle = client.add_ptrace_observer(
            0x11,
            tid=456,
            configured_start=0x400000,
            configured_end=0x401000,
        )
        self.assertEqual(handle, 0x77)
        self.assertEqual(requests[0][0], CMD_OBSERVER_ADD)
        self.assertEqual(
            struct.unpack("!QII6Q", requests[0][1]),
            (0x11, 456, 3, 0x400000, 0x401000, 0, 0, 0, 0),
        )
        client.enable_ptrace_observer(handle)
        client.disable_ptrace_observer(handle)
        client.clear_ptrace_observer(handle)
        self.assertEqual(
            [item[0] for item in requests[1:]],
            [CMD_OBSERVER_ENABLE, CMD_OBSERVER_DISABLE, CMD_OBSERVER_CLEAR],
        )

        record = OBSERVER_RECORD.pack(
            1,
            OBSERVER_F_USER_MODE | OBSERVER_F_X2_CAPTURED,
            9,
            123456789,
            0x400100,
            0x400100,
            123,
            456,
            2,
            4,
            4,
            0,
            777,
            2,
            12,
            12,
            *range(31),
            0x70000000,
            0x400100,
            0,
            9,
            -1,
            0,
            b"abcdefghijkl",
            0,
        )
        response = HIT_RESPONSE_HEADER.pack(
            handle, 1, OBSERVER_RECORD_SIZE, 0, 9, 9, 0
        ) + record
        batch = client._parse_ptrace_observer_records(handle, 8, 1, response)
        self.assertEqual(batch.records[0].registers, tuple(range(31)))
        self.assertEqual(batch.records[0].x2_data, b"abcdefghijkl")
        self.assertEqual(batch.records[0].pc, 0x400100)

    def test_software_sampler_request_controls_and_record_layout(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.close = lambda: None
        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_SW_SAMPLING,
            128,
            256,
            0,
        )
        requests = []

        def request(command, payload=b""):
            requests.append((command, payload))
            return struct.pack("!Q", 0x66) if command == CMD_SW_SAMPLE_ADD else b""

        client._request = request
        handle = client.add_software_sampler(
            0x11,
            123,
            period_ns=500_000,
            pc_start=0x400000,
            pc_end=0x401000,
        )
        self.assertEqual(handle, 0x66)
        self.assertEqual(requests[0][0], CMD_SW_SAMPLE_ADD)
        self.assertEqual(
            struct.unpack("!QIIQQQII", requests[0][1]),
            (0x11, 123, 0, 500_000, 0x400000, 0x401000, 1, 0),
        )
        client.enable_software_sampler(handle)
        client.disable_software_sampler(handle)
        client.clear_software_samplers(handle)
        self.assertEqual(
            [item[0] for item in requests[1:]],
            [CMD_SW_SAMPLE_ENABLE, CMD_SW_SAMPLE_DISABLE, CMD_SW_SAMPLE_CLEAR],
        )

        record = SAMPLE_RECORD.pack(
            1,
            7,
            9,
            123456789,
            123,
            456,
            2,
            SAMPLE_F_USER_MODE | SAMPLE_F_PC_FILTER_MATCH,
            *range(31),
            0x70000000,
            0x400100,
            0,
            9,
            -1,
            0,
        )
        response = HIT_RESPONSE_HEADER.pack(0x66, 1, SAMPLE_RECORD_SIZE, 0, 9, 9, 0)
        response += record
        batch = client._parse_software_samples(0x66, 8, 1, response)
        self.assertEqual(batch.samples[0].registers, tuple(range(31)))
        self.assertEqual(batch.samples[0].pc, 0x400100)
        self.assertEqual(batch.samples[0].syscallno, -1)

    def test_software_sampler_frame_v2_request_and_record_layout(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.close = lambda: None
        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_SW_SAMPLING,
            128,
            256,
            0,
        )
        requests = []
        frame = b"0123456789abcdef"
        record = SAMPLE_RECORD_FRAME.pack(
            SAMPLE_RECORD_FRAME_VERSION,
            7,
            9,
            123456789,
            123,
            456,
            2,
            SAMPLE_F_USER_MODE | SAMPLE_F_FRAME_ATTEMPTED | SAMPLE_F_FRAME_CAPTURED,
            *range(31),
            0x70000000,
            0x400100,
            0,
            9,
            -1,
            0,
            frame,
            SAMPLE_FRAME_SIZE,
            SAMPLE_FRAME_SIZE,
        )
        response = HIT_RESPONSE_HEADER.pack(
            0x66, 1, SAMPLE_RECORD_FRAME_SIZE, 0, 9, 9, 0
        ) + record

        def request(command, payload=b""):
            requests.append((command, payload))
            if command == CMD_SW_SAMPLE_ADD:
                return struct.pack("!Q", 0x66)
            if command == CMD_SW_SAMPLE_GET:
                return response
            return b""

        client._request = request
        handle = client.add_software_sampler(0x11, 123, frame_capture=True)
        self.assertEqual(handle, 0x66)
        self.assertEqual(
            struct.unpack("!QIIQQQII", requests[0][1]),
            (0x11, 123, 0, 500_000, 0, 0, 2, 0),
        )
        batch = client.get_software_samples(
            handle, after_sequence=8, capacity=1, frame_capture=True
        )
        self.assertEqual(struct.unpack("!QQHHI", requests[1][1])[-1], 1)
        self.assertEqual(batch.samples[0].version, SAMPLE_RECORD_FRAME_VERSION)
        self.assertEqual(batch.samples[0].frame_data, frame)
        self.assertEqual(batch.samples[0].frame_status, SAMPLE_FRAME_SIZE)
        self.assertEqual(batch.samples[0].frame_size, SAMPLE_FRAME_SIZE)

        broken = bytearray(response)
        struct.pack_into("!I", broken, HIT_RESPONSE_HEADER.size + 36, SAMPLE_F_USER_MODE)
        with self.assertRaises(MemBridgeError):
            client._parse_software_samples(
                handle, 8, 1, bytes(broken), frame_capture=True
            )

    def test_software_sampler_requires_capability_and_valid_range(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.close = lambda: None
        client.info = lambda: BridgeInfo(3, 2, PROTOCOL_V2_CAPABILITIES, 128, 256, 0)
        with self.assertRaises(MemBridgeError):
            client.add_software_sampler(1, 123)
        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_SW_SAMPLING,
            128,
            256,
            0,
        )
        with self.assertRaises(ValueError):
            client.add_software_sampler(1, 123, pc_start=0x400000)
        with self.assertRaises(ValueError):
            client.add_software_sampler(
                1, 123, pc_start=0x401000, pc_end=0x400000
            )

    def test_hwbp_capture_add_and_extended_hit_layout(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client._capture_breakpoints = set()
        client.close = lambda: None
        client.info = lambda: BridgeInfo(
            3,
            2,
            PROTOCOL_V2_CAPABILITIES | CAP_HWBP_HIT_MEMORY,
            128,
            256,
            0,
        )
        captured_requests = []

        def request(command, payload=b""):
            captured_requests.append((command, payload))
            return struct.pack("!Q", 0x55)

        client._request = request
        handle = client.add_breakpoint(
            0x11,
            123,
            0x400000,
            BreakpointType.EXECUTE,
            4,
            captures=(
                HwbpMemoryCapture.absolute(0x500000, 4),
                HwbpMemoryCapture.register("x2", -16, 8),
            ),
        )
        self.assertEqual(handle, 0x55)
        command, payload = captured_requests[0]
        self.assertEqual(command, CMD_HWBP_ADD_CAPTURE)
        self.assertEqual(len(payload), 40 + 2 * 24)
        self.assertEqual(struct.unpack_from("!QIIQII", payload),
                         (0x11, 123, 4, 0x400000, 4, 0))
        self.assertEqual(struct.unpack_from("!HHHH", payload, 32), (1, 2, 12, 0))
        self.assertEqual(struct.unpack_from("!HHHHQq", payload, 40),
                         (1, 0, 4, 0, 0x500000, 0))
        self.assertEqual(struct.unpack_from("!HHHHQq", payload, 64),
                         (2, 2, 8, 0, 0, -16))

        record = bytearray(HIT_CAPTURE_RECORD_SIZE)
        legacy = HIT_RECORD.pack(
            HIT_CAPTURE_VERSION,
            3,
            8,
            123456789,
            0x400000,
            0x400000,
            123,
            123,
            2,
            BreakpointType.EXECUTE,
            4,
            3,
            *range(31),
            0x70000000,
            0x400000,
            0,
            9,
            -1,
            0,
        )
        record[:HIT_RECORD_SIZE] = legacy
        HIT_CAPTURE_HEADER.pack_into(record, HIT_RECORD_SIZE, 1, 2, 0, 12, 0)
        result_base = HIT_RECORD_SIZE + HIT_CAPTURE_HEADER.size
        HIT_CAPTURE_RESULT.pack_into(record, result_base, 0x500000, 4, 4, 0, 4)
        HIT_CAPTURE_RESULT.pack_into(record, result_base + 24, 0x600000, 8, -14, 4, 0)
        data_base = result_base + 8 * HIT_CAPTURE_RESULT.size
        record[data_base : data_base + 4] = b"ABCD"
        response = HIT_RESPONSE_HEADER.pack(0x55, 1, HIT_CAPTURE_RECORD_SIZE, 0, 8, 8, 0)
        response += record
        batch = client._parse_hit_response(0x55, 7, 1, bytes(response))
        self.assertEqual(batch.hits[0].captures[0].data, b"ABCD")
        self.assertEqual(batch.hits[0].captures[1].address, 0x600000)
        self.assertEqual(batch.hits[0].captures[1].status, -14)
        self.assertEqual(batch.hits[0].captures[1].data, b"")

        record[data_base + 4] = 0xA5
        with self.assertRaises(MemBridgeError):
            client._parse_hit_response(
                0x55,
                7,
                1,
                HIT_RESPONSE_HEADER.pack(
                    0x55, 1, HIT_CAPTURE_RECORD_SIZE, 0, 8, 8, 0
                )
                + record,
            )

    def test_hwbp_capture_requires_capability(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client._capture_breakpoints = set()
        client.close = lambda: None
        client.info = lambda: BridgeInfo(3, 2, PROTOCOL_V2_CAPABILITIES, 128, 256, 0)
        with self.assertRaises(MemBridgeError):
            client.add_breakpoint(
                1,
                123,
                0x400000,
                BreakpointType.EXECUTE,
                4,
                captures=(HwbpMemoryCapture.register("x0", 0, 8),),
            )

    def test_snapshot_stream_decodes_metadata_and_preserves_order(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.info = lambda: BridgeInfo(3, 2, CAP_SNAPSHOT_STREAM, 128, 256, 0)
        nested = struct.pack("!HH", 2, 0)
        nested += struct.pack("!iHH", 4, 4, 0) + b"ABCD"
        nested += struct.pack("!iHH", 2, 2, 0) + b"EF"
        snapshot = struct.pack(
            "!QQQQHHQIIIIHH",
            0x77, 1, 10_000_000, 3, 2, 0, 0, 11, 2, 0, 8333, 1, 0,
        ) + nested
        responses = [struct.pack("!QQ", 0x77, 1), snapshot]
        client._request = lambda command, payload=b"": responses.pop(0)
        sub = client.snapshot_subscribe(9, [(0x1000, 4), (0x1000, 2)])
        sample = sub.read(wait_ms=0)
        self.assertEqual(sample.sequence, 1)
        self.assertEqual(sample.descriptor_generation, 3)
        self.assertEqual([item.data for item in sample.results], [b"ABCD", b"EF"])

    def test_snapshot_stream_falls_back_to_target_batch(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        client.info = lambda: BridgeInfo(3, 2, 0, 128, 256, 0)
        client.batch_read_handle = lambda handle, items: [
            ReadResult(address, size, size, b"X" * size)
            for address, size in items
        ]
        sub = client.snapshot_subscribe(9, [(0x1000, 1), (0x1000, 2)])
        sample = sub.read(wait_ms=0)
        self.assertTrue(sub.fallback)
        self.assertEqual(sample.sequence, 1)
        self.assertEqual([item.requested_size for item in sample.results], [1, 2])

    def test_snapshot_unsubscribe_uses_versioned_16_byte_payload(self) -> None:
        client = MemBridgeClient.__new__(MemBridgeClient)
        client._protocol_version = PROTOCOL_VERSION_V2
        captured = []

        def request(command, payload=b""):
            captured.append((command, payload))
            return b""

        client._request = request
        client.snapshot_unsubscribe(0x77)
        self.assertEqual(len(captured), 1)
        command, payload = captured[0]
        self.assertEqual(command, CMD_SNAPSHOT_UNSUBSCRIBE)
        self.assertEqual(len(payload), 16)
        self.assertEqual(struct.unpack("!QHHI", payload), (0x77, 1, 0, 0))

    def test_hwbp_hit_record_golden_layout(self) -> None:
        values = (
            1,
            2,
            3,
            4,
            5,
            6,
            7,
            8,
            9,
            BreakpointType.WRITE,
            8,
            3,
            *range(31),
            0x1111111111111111,
            0x2222222222222222,
            0x3333333333333333,
            0x4444444444444444,
            -5,
            0,
        )
        record = HIT_RECORD.pack(*values)
        self.assertEqual(HIT_RECORD.size, HIT_RECORD_SIZE)
        self.assertEqual(len(record), 352)
        self.assertEqual(struct.unpack_from("!Q", record, 312)[0], values[43])
        self.assertEqual(struct.unpack_from("!Q", record, 320)[0], values[44])
        self.assertEqual(struct.unpack_from("!Q", record, 328)[0], values[45])
        self.assertEqual(struct.unpack_from("!Q", record, 336)[0], values[46])
        self.assertEqual(struct.unpack_from("!iI", record, 344), (-5, 0))

    def test_plaintext_is_restricted_to_numeric_loopback(self) -> None:
        token = bytes(range(32))
        with self.assertRaises(ValueError):
            MemBridgeClient("127.0.0.1", token)
        for host in ("localhost", "192.168.42.2"):
            with self.subTest(host=host), self.assertRaises(ValueError):
                MemBridgeClient(host, token, allow_plaintext_loopback=True)

    def test_source_address_is_validated_and_bound(self) -> None:
        token = bytes(range(32))
        for source_address in ("localhost", "::1", "0.0.0.0"):
            with self.subTest(source_address=source_address), self.assertRaises(ValueError):
                MemBridgeClient(
                    "127.0.0.1",
                    token,
                    allow_plaintext_loopback=True,
                    source_address=source_address,
                )

        client = MemBridgeClient(
            "127.0.0.1",
            token,
            allow_plaintext_loopback=True,
            source_address="127.0.0.1",
        )
        raw_socket = mock.Mock()
        with (
            mock.patch(
                "membridge_client.socket.create_connection", return_value=raw_socket
            ) as create_connection,
            mock.patch.object(client, "_request"),
        ):
            client.connect()
        create_connection.assert_called_once_with(
            ("127.0.0.1", DEFAULT_PORT),
            timeout=DEFAULT_TIMEOUT,
            source_address=("127.0.0.1", 0),
        )
        client.close()

    def test_persistent_session(self) -> None:
        token = bytes(range(32))
        with FakeServer(token) as server:
            with MemBridgeClient(
                "127.0.0.1",
                token,
                port=server.port,
                allow_plaintext_loopback=True,
            ) as client:
                info = client.info()
                self.assertEqual(info.max_batch, 128)
                self.assertGreaterEqual(client.ping(), 0)
                results = client.batch_read(123, [(0x400000, 4)])
                self.assertEqual(results[0].data, b"\x7fELF")
                self.assertEqual(results[0].status, 4)

    def test_protocol_v2_target_and_hwbp_workflow(self) -> None:
        token = bytes(range(32))
        with FakeV2Server(token) as server:
            with MemBridgeClient(
                "127.0.0.1",
                token,
                port=server.port,
                allow_plaintext_loopback=True,
                protocol_version=PROTOCOL_VERSION_V2,
            ) as client:
                info = client.info()
                self.assertEqual(info.protocol_version, PROTOCOL_VERSION_V2)
                self.assertEqual(info.hit_record_size, HIT_RECORD_SIZE)
                self.assertEqual(
                    info.capabilities,
                    PROTOCOL_V2_CAPABILITIES | CAP_READ_DISCOVERY | (1 << 31),
                )

                identities = client.find_processes("target")
                self.assertEqual(len(identities), 1)
                self.assertEqual(identities[0].pid, 123)
                self.assertEqual(identities[0].starttime, FakeV2Server.STARTTIME)

                results = client.batch_read(123, [(0x400000, 4)])
                self.assertEqual(results[0].data, b"\x7fELF")

                with client.target(123) as target:
                    self.assertEqual(target.handle, FakeV2Server.TARGET_HANDLE)
                    self.assertEqual(target.starttime, FakeV2Server.STARTTIME)
                    first_page = target.maps(capacity=1)
                    self.assertTrue(first_page.more)
                    self.assertEqual(first_page.next_after_start, 0x400000)
                    self.assertEqual(first_page.mappings[0].name, "base.apk")
                    second_page = target.maps(
                        after_start=first_page.next_after_start, capacity=1
                    )
                    self.assertFalse(second_page.more)
                    self.assertEqual(second_page.next_after_start, 0)
                    self.assertEqual(second_page.mappings[0].start, 0x700000)
                    breakpoint = target.add_breakpoint(
                        123, 0x400000, BreakpointType.WRITE, 8
                    )
                    self.assertEqual(
                        breakpoint, FakeV2Server.BREAKPOINT_HANDLE
                    )
                    client.enable_breakpoint(breakpoint)
                    client.disable_breakpoint(breakpoint)
                    hit_batch = client.get_hits(
                        breakpoint,
                        after_sequence=7,
                        capacity=1,
                        wait_ms=100,
                    )
                    self.assertEqual(hit_batch.next_sequence, 8)
                    self.assertEqual(len(hit_batch.hits), 1)
                    self.assertEqual(hit_batch.hits[0].registers, tuple(range(31)))
                    self.assertEqual(hit_batch.hits[0].syscallno, -1)
                    client.clear_breakpoints(breakpoint)
                client.reset_session()

    def test_protocol_v2_limits_and_v1_rejection(self) -> None:
        token = bytes(range(32))
        v1_client = MemBridgeClient(
            "127.0.0.1", token, allow_plaintext_loopback=True
        )
        with self.assertRaises(MemBridgeError):
            v1_client.open_target(123)

        v2_client = MemBridgeClient(
            "127.0.0.1",
            token,
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        with self.assertRaises(ValueError):
            v2_client.get_hits(1, capacity=MAX_HITS + 1)
        with self.assertRaises(ValueError):
            v2_client.get_hits(1, wait_ms=MAX_WAIT_MS + 1)
        with self.assertRaises(ValueError):
            v2_client.add_breakpoint(1, 123, 0x400003, "x", 4)
        with self.assertRaises(ValueError):
            v2_client.add_breakpoint(
                1, 123, 0xFFFFFFFFFFFFFFFC, "x", 4
            )
        with self.assertRaises(ValueError):
            v2_client.find_processes("")
        with self.assertRaises(ValueError):
            v2_client.find_processes("x" * 16)
        with self.assertRaises(ValueError):
            v2_client.target_maps(1, after_start=-1)
        with self.assertRaises(ValueError):
            v2_client.target_maps(1, capacity=MAX_DISCOVERED_MAPS + 1)

    def test_discovery_capability_is_optional(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        response = struct.pack(
            "!HHI10HI",
            3,
            PROTOCOL_VERSION_V2,
            PROTOCOL_V2_CAPABILITIES,
            128,
            256,
            0,
            MAX_TARGETS,
            MAX_BREAKPOINTS,
            MAX_HITS,
            HIT_RECORD_SIZE,
            SESSION_LEASE_MS,
            MAX_WAIT_MS,
            0,
            0,
        )
        with mock.patch.object(client, "_request", return_value=response):
            self.assertFalse(client.info().capabilities & CAP_READ_DISCOVERY)

    def test_process_scan_requires_advertised_capability(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        unavailable = mock.Mock(capabilities=PROTOCOL_V2_CAPABILITIES)
        with (
            mock.patch.object(client, "info", return_value=unavailable),
            mock.patch.object(client, "_request") as request,
        ):
            with self.assertRaisesRegex(MemBridgeError, "PROCESS_SCAN"):
                client.scan_processes("target")
        request.assert_not_called()

    def test_process_scan_uses_advertised_capability(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        available = mock.Mock(
            capabilities=PROTOCOL_V2_CAPABILITIES | CAP_PROCESS_SCAN
        )
        with (
            mock.patch.object(client, "info", return_value=available),
            mock.patch.object(client, "_request", return_value=b"\x00\x00\x00\x00") as request,
        ):
            self.assertEqual(client.scan_processes("target"), ())
        request.assert_called_once_with(
            CMD_PROCESS_SCAN, struct.pack("!HHI", 6, 0, 0) + b"target"
        )

    def test_game_scan_pins_discovered_starttime(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        hit = mock.Mock(pid=123, starttime=456, comm="target", cmdline="target")
        target_context = mock.MagicMock()
        target_context.__enter__.return_value.maps.return_value = mock.Mock(
            maps=(), has_more=False
        )
        with (
            mock.patch.object(client, "scan_whitelist", return_value=(hit,)),
            mock.patch.object(client, "target", return_value=target_context) as target,
        ):
            results = client.find_game_processes(patterns=["target"])
        self.assertEqual(len(results), 1)
        target.assert_called_once_with(123, expected_starttime=456)

    def test_discovery_rejects_malformed_records(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        malformed_process = struct.pack(
            "!HHIIQ16s",
            1,
            0,
            123,
            0,
            1,
            b"wrong".ljust(16, b"\x00"),
        )
        with mock.patch.object(client, "_request", return_value=malformed_process):
            with self.assertRaises(MemBridgeError):
                client.find_processes("target")

        malformed_map_page = struct.pack("!QHHI", 1, 0, 96, 1)
        with mock.patch.object(client, "_request", return_value=malformed_map_page):
            with self.assertRaises(MemBridgeError):
                client.target_maps(1)

    def test_target_context_preserves_primary_error_when_close_fails(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        with (
            mock.patch.object(
                client,
                "open_target",
                return_value=TargetHandle(7, 8),
            ),
            mock.patch.object(
                client,
                "close_target",
                side_effect=MemBridgeError("close failed"),
            ) as close_target,
            mock.patch.object(client, "close") as close_connection,
        ):
            with self.assertRaisesRegex(RuntimeError, "primary"):
                with client.target(123):
                    raise RuntimeError("primary")
        close_target.assert_called_once_with(TargetHandle(7, 8))
        close_connection.assert_called_once_with()

    def test_remote_error_preserves_the_connection(self) -> None:
        # A matched remote status is a complete request/response result: the
        # stream stays byte-aligned and the daemon session (with every target,
        # snapshot stream and HWBP handle) must survive recoverable errors.
        client = MemBridgeClient(
            "127.0.0.1", bytes(range(32)), allow_plaintext_loopback=True
        )
        connection = mock.Mock()
        client._socket = connection
        response_header = HEADER.pack(
            MAGIC,
            PROTOCOL_VERSION,
            CMD_INFO,
            1,
            0,
            -2,
        )
        with mock.patch.object(client, "_recv_exact", return_value=response_header):
            with self.assertRaises(MemBridgeRemoteError):
                client._request(CMD_INFO)
        connection.close.assert_not_called()
        self.assertIs(client._socket, connection)
        client.close()

    def test_data_plane_remote_errors_preserve_the_connection(self) -> None:
        # SNAPSHOT_READ EAGAIN and dead-stream ENOENT/ESTALE are application
        # results; closing the socket here rotated the daemon session and
        # destroyed unrelated handles owned by the Feed.
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        connection = mock.Mock()
        client._socket = connection
        for request_id, status in enumerate(
            (-errno.EAGAIN, -errno.ENOENT, -errno.ESTALE), start=1
        ):
            response_header = HEADER.pack(
                MAGIC,
                PROTOCOL_VERSION_V2,
                CMD_SNAPSHOT_READ,
                request_id,
                0,
                status,
            )
            with mock.patch.object(client, "_recv_exact", return_value=response_header):
                with self.assertRaises(MemBridgeRemoteError) as raised:
                    client._request(
                        CMD_SNAPSHOT_READ,
                        struct.pack("!QQHHI", 7, 0, 0, 1, 1),
                    )
            self.assertEqual(raised.exception.status, status)
        connection.close.assert_not_called()
        self.assertIs(client._socket, connection)
        client.close()

    def test_transport_failure_still_closes_the_connection(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1", bytes(range(32)), allow_plaintext_loopback=True
        )
        connection = mock.Mock()
        client._socket = connection
        with mock.patch.object(
            client, "_recv_exact", side_effect=ConnectionError("gone")
        ):
            with self.assertRaises(ConnectionError):
                client._request(CMD_INFO)
        connection.close.assert_called_once_with()
        self.assertIsNone(client._socket)

    def test_protocol_mismatch_still_closes_the_connection(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1", bytes(range(32)), allow_plaintext_loopback=True
        )
        connection = mock.Mock()
        client._socket = connection
        response_header = HEADER.pack(
            MAGIC,
            PROTOCOL_VERSION,
            CMD_PING,  # does not match the CMD_INFO request
            1,
            0,
            0,
        )
        with mock.patch.object(client, "_recv_exact", return_value=response_header):
            with self.assertRaises(MemBridgeError):
                client._request(CMD_INFO)
        connection.close.assert_called_once_with()
        self.assertIsNone(client._socket)

    def test_control_plane_enoent_preserves_the_connection(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        connection = mock.Mock()
        client._socket = connection
        response_header = HEADER.pack(
            MAGIC,
            PROTOCOL_VERSION_V2,
            CMD_HWBP_CLEAR,
            1,
            0,
            -2,
        )
        with mock.patch.object(client, "_recv_exact", return_value=response_header):
            with self.assertRaises(MemBridgeRemoteError):
                client._request(CMD_HWBP_CLEAR, struct.pack("!Q", 7))
        connection.close.assert_not_called()
        self.assertIs(client._socket, connection)
        client.close()

    def test_snapshot_unsubscribe_enoent_preserves_the_connection(self) -> None:
        client = MemBridgeClient(
            "127.0.0.1",
            bytes(range(32)),
            allow_plaintext_loopback=True,
            protocol_version=PROTOCOL_VERSION_V2,
        )
        connection = mock.Mock()
        client._socket = connection
        response_header = HEADER.pack(
            MAGIC,
            PROTOCOL_VERSION_V2,
            CMD_SNAPSHOT_UNSUBSCRIBE,
            1,
            0,
            -2,
        )
        with mock.patch.object(client, "_recv_exact", return_value=response_header):
            with self.assertRaises(MemBridgeRemoteError):
                client._request(
                    CMD_SNAPSHOT_UNSUBSCRIBE,
                    struct.pack("!QHHI", 7, 1, 0, 0),
                )
        connection.close.assert_not_called()
        self.assertIs(client._socket, connection)
        client.close()

    def test_tls_cli_arguments_must_be_provided_together(self) -> None:
        with self.assertRaises(SystemExit):
            parse_args(
                [
                    "--token-file",
                    "token.bin",
                    "--tls-ca",
                    "ca.pem",
                    "ping",
                ]
            )

        args = parse_args(
            [
                "--token-file",
                "token.bin",
                "--tls-ca",
                "ca.pem",
                "--tls-cert",
                "client.pem",
                "--tls-key",
                "client.key",
                "--server-name",
                "membridge.local",
                "ping",
            ]
        )
        self.assertEqual(args.tls_ca, Path("ca.pem"))
        self.assertEqual(args.server_name, "membridge.local")

        stored = parse_args(["--credential-store", "device.mbcred", "info"])
        self.assertEqual(stored.credential_store, Path("device.mbcred"))
        protocol_v2 = parse_args(
            [
                "--credential-store",
                "device.mbcred",
                "--protocol-version",
                "2",
                "info",
            ]
        )
        self.assertEqual(protocol_v2.protocol_version, PROTOCOL_VERSION_V2)
        process_find = parse_args(
            [
                "--credential-store",
                "device.mbcred",
                "--protocol-version",
                "2",
                "process-find",
                "target",
            ]
        )
        self.assertEqual(process_find.command, "process-find")
        self.assertEqual(process_find.name, "target")
        maps = parse_args(
            [
                "--credential-store",
                "device.mbcred",
                "--protocol-version",
                "2",
                "maps",
                "123",
                "--after-start",
                "0x400000",
                "--capacity",
                "1",
            ]
        )
        self.assertEqual(maps.command, "maps")
        self.assertEqual(maps.after_start, 0x400000)
        self.assertEqual(maps.capacity, 1)
        source_bound = parse_args(
            [
                "--credential-store",
                "device.mbcred",
                "--source-address",
                "192.168.42.2",
                "info",
            ]
        )
        self.assertEqual(source_bound.source_address, "192.168.42.2")
        with self.assertRaises(SystemExit):
            parse_args(
                [
                    "--credential-store",
                    "device.mbcred",
                    "--source-address",
                    "::1",
                    "info",
                ]
            )
        with self.assertRaises(SystemExit):
            parse_args(
                [
                    "--credential-store",
                    "device.mbcred",
                    "--tls-ca",
                    "ca.pem",
                    "info",
                ]
            )

    def test_token_loader_requires_exact_regular_file(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "token.bin"
            path.write_bytes(bytes(range(32)))
            self.assertEqual(load_token(path), bytes(range(32)))
            path.write_bytes(bytes(range(33)))
            with self.assertRaises(ValueError):
                load_token(path)

    def test_dpapi_payload_contract(self) -> None:
        files = {
            "ca-cert.pem": b"-----BEGIN CERTIFICATE-----\nCA\n-----END CERTIFICATE-----\n",
            "client-cert.pem": b"-----BEGIN CERTIFICATE-----\nCLIENT\n-----END CERTIFICATE-----\n",
            "client-key.pem": b"-----BEGIN PRIVATE KEY-----\nKEY\n-----END PRIVATE KEY-----\n",
            "membridge.token": bytes(range(32)),
        }
        payload = json.dumps(
            {
                "schema": 1,
                "device_serial": "479dd1a7",
                "generation": "20260717-abcdef01",
                "server_name": "membridge.local",
                "created_utc": "2026-07-17T00:00:00Z",
                "files": {
                    name: base64.b64encode(value).decode("ascii")
                    for name, value in files.items()
                },
            }
        ).encode()
        credentials = _parse_credential_payload(payload)
        self.assertEqual(credentials.device_serial, "479dd1a7")
        self.assertEqual(credentials.token, bytes(range(32)))

        invalid = json.loads(payload)
        invalid["files"]["membridge.token"] = base64.b64encode(b"short").decode()
        with self.assertRaises(ValueError):
            _parse_credential_payload(json.dumps(invalid).encode())

    @mock.patch("membridge_client.tempfile.TemporaryDirectory")
    @mock.patch("membridge_client.ssl.SSLContext")
    def test_dpapi_tls_context_deletes_temporary_key_material(
        self, ssl_context: mock.Mock, temporary_directory: mock.Mock
    ) -> None:
        actual_directory = Path(tempfile.mkdtemp(prefix="membridge-client-test-"))
        self.addCleanup(actual_directory.rmdir)

        class ObservedTemporaryDirectory:
            def __enter__(self) -> str:
                return str(actual_directory)

            def __exit__(self, *exc_info: object) -> None:
                for child in actual_directory.iterdir():
                    child.unlink()

        temporary_directory.return_value = ObservedTemporaryDirectory()
        credentials = StoredCredentials(
            device_serial="479dd1a7",
            generation="20260717-abcdef01",
            server_name="membridge.local",
            token=bytes(range(32)),
            ca_pem=b"-----BEGIN CERTIFICATE-----\nCA\n-----END CERTIFICATE-----\n",
            client_cert_pem=b"-----BEGIN CERTIFICATE-----\nCLIENT\n-----END CERTIFICATE-----\n",
            client_key_pem=b"-----BEGIN PRIVATE KEY-----\nKEY\n-----END PRIVATE KEY-----\n",
        )
        create_tls_context_pem(credentials)
        context = ssl_context.return_value
        context.load_verify_locations.assert_called_once_with(
            cadata=credentials.ca_pem.decode("ascii")
        )
        context.load_cert_chain.assert_called_once()
        self.assertEqual(list(actual_directory.iterdir()), [])

    @mock.patch("membridge_client.ssl.SSLContext")
    def test_tls_context_is_strict_tls13_mtls(
        self, ssl_context: mock.Mock
    ) -> None:
        context = ssl_context.return_value

        result = create_tls_context(
            Path("ca.pem"),
            Path("client.pem"),
            Path("client.key"),
        )

        self.assertIs(result, context)
        ssl_context.assert_called_once_with(ssl.PROTOCOL_TLS_CLIENT)
        self.assertEqual(context.minimum_version, ssl.TLSVersion.TLSv1_3)
        self.assertEqual(context.maximum_version, ssl.TLSVersion.TLSv1_3)
        self.assertEqual(context.verify_mode, ssl.CERT_REQUIRED)
        self.assertTrue(context.check_hostname)
        self.assertIsNone(context.keylog_filename)
        context.load_verify_locations.assert_called_once_with(cafile="ca.pem")
        context.load_cert_chain.assert_called_once_with(
            certfile="client.pem",
            keyfile="client.key",
        )
        context.set_alpn_protocols.assert_called_once_with([ALPN_PROTOCOL])

    @mock.patch("membridge_client.ssl.SSLContext")
    def test_protocol_v2_tls_context_uses_v2_alpn(
        self, ssl_context: mock.Mock
    ) -> None:
        create_tls_context(
            Path("ca.pem"),
            Path("client.pem"),
            Path("client.key"),
            protocol_version=PROTOCOL_VERSION_V2,
        )
        ssl_context.return_value.set_alpn_protocols.assert_called_once_with(
            [ALPN_PROTOCOL_V2]
        )


if __name__ == "__main__":
    unittest.main()
