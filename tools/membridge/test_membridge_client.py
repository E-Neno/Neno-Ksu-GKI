from __future__ import annotations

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
    CMD_AUTH,
    CMD_BATCH_READ,
    CMD_INFO,
    CMD_PING,
    HEADER,
    MAGIC,
    PROTOCOL_VERSION,
    MemBridgeClient,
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


class MemBridgeClientTest(unittest.TestCase):
    def test_plaintext_is_restricted_to_numeric_loopback(self) -> None:
        token = bytes(range(32))
        with self.assertRaises(ValueError):
            MemBridgeClient("127.0.0.1", token)
        for host in ("localhost", "192.168.42.2"):
            with self.subTest(host=host), self.assertRaises(ValueError):
                MemBridgeClient(host, token, allow_plaintext_loopback=True)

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

    def test_token_loader_requires_exact_regular_file(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "token.bin"
            path.write_bytes(bytes(range(32)))
            self.assertEqual(load_token(path), bytes(range(32)))
            path.write_bytes(bytes(range(33)))
            with self.assertRaises(ValueError):
                load_token(path)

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


if __name__ == "__main__":
    unittest.main()
