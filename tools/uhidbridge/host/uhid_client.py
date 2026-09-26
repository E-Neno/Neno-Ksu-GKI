#!/usr/bin/env python3
"""Visible UHID touchscreen controller for the NCM TLS bridge."""

from __future__ import annotations

import argparse
import os
import socket
import ssl
import struct
import sys
import tempfile
from pathlib import Path

from pixel_mapping import Crop, PixelMapper

TOOLS_DIRECTORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(TOOLS_DIRECTORY / "membridge"))
from membridge_client import StoredCredentials, load_credential_store  # noqa: E402

MAGIC = b"UHB1"
VERSION = 1
HEADER = struct.Struct("!4sHHIIi")
CMD_INFO, CMD_CREATE, CMD_TOUCH, CMD_DESTROY = 2, 3, 4, 5
ACTION_DOWN, ACTION_MOVE, ACTION_UP = 1, 2, 3
TOUCH = struct.Struct("!BBHHH")
ALPN = "uhid/1"


class Client:
    def __init__(self, sock: ssl.SSLSocket) -> None:
        self.sock = sock
        self.request = 0

    def call(self, command: int, payload: bytes = b"") -> bytes:
        self.request += 1
        frame = HEADER.pack(MAGIC, VERSION, command, self.request, len(payload), 0)
        self.sock.sendall(frame + payload)
        header = recv_exact(self.sock, HEADER.size)
        magic, version, response_command, request, length, status = HEADER.unpack(header)
        if (magic, version, response_command, request) != (MAGIC, VERSION, command, self.request):
            raise RuntimeError("invalid bridge response header")
        if length > 4096:
            raise RuntimeError("bridge response is too large")
        body = recv_exact(self.sock, length)
        if status:
            raise OSError(-status, f"bridge command failed: {-status}")
        return body


def recv_exact(sock: socket.socket, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise ConnectionError("bridge closed the connection")
        data.extend(chunk)
    return bytes(data)


def _write_private_temp(path: Path, data: bytes) -> None:
    descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(descriptor, "wb", closefd=True) as file:
        file.write(data)


def create_tls_context_pem(credentials: StoredCredentials) -> ssl.SSLContext:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.verify_mode = ssl.CERT_REQUIRED
    context.check_hostname = True
    context.keylog_filename = None
    context.load_verify_locations(cadata=credentials.ca_pem.decode("ascii"))
    with tempfile.TemporaryDirectory(prefix="uhidbridge-tls-") as directory:
        os.chmod(directory, 0o700)
        cert_path = Path(directory) / "client-cert.pem"
        key_path = Path(directory) / "client-key.pem"
        _write_private_temp(cert_path, credentials.client_cert_pem)
        _write_private_temp(key_path, credentials.client_key_pem)
        context.load_cert_chain(certfile=str(cert_path), keyfile=str(key_path))
    context.set_alpn_protocols([ALPN])
    return context


def create_tls_context_files(ca: Path, cert: Path, key: Path) -> ssl.SSLContext:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.maximum_version = ssl.TLSVersion.TLSv1_3
    context.verify_mode = ssl.CERT_REQUIRED
    context.check_hostname = True
    context.keylog_filename = None
    context.load_verify_locations(cafile=str(ca))
    context.load_cert_chain(certfile=str(cert), keyfile=str(key))
    context.set_alpn_protocols([ALPN])
    return context


def connect(args: argparse.Namespace) -> Client:
    if args.credential_store is not None:
        credentials = load_credential_store(args.credential_store)
        context = create_tls_context_pem(credentials)
        server_name = credentials.server_name
    else:
        context = create_tls_context_files(args.ca, args.cert, args.key)
        server_name = args.server_name
    raw = socket.create_connection(
        (args.host, args.port),
        timeout=args.timeout,
        source_address=(args.source_address, 0),
    )
    tls = context.wrap_socket(raw, server_hostname=server_name)
    if tls.selected_alpn_protocol() != ALPN:
        tls.close()
        raise RuntimeError("server did not negotiate uhid/1")
    return Client(tls)


def parse_info(payload: bytes) -> dict[str, int | str]:
    if len(payload) != 80:
        raise RuntimeError("unexpected INFO size")
    version, contacts, max_x, max_y, vendor, product = struct.unpack("!HHHHII", payload[:16])
    name = payload[16:80].split(b"\0", 1)[0].decode("utf-8", "replace")
    return {
        "version": version,
        "contacts": contacts,
        "max_x": max_x,
        "max_y": max_y,
        "vendor": vendor,
        "product": product,
        "name": name,
        "created": payload[78],
    }


def print_info(info: dict[str, int | str]) -> None:
    print(f"name={info['name']} vendor=0x{int(info['vendor']):08x} "
          f"product=0x{int(info['product']):08x} contacts={info['contacts']} "
          f"logical_range={info['max_x']}x{info['max_y']} created={info['created']}")


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="192.168.42.1")
    parser.add_argument("--port", type=int, default=27444)
    parser.add_argument("--source-address", default="192.168.42.2")
    parser.add_argument("--timeout", type=float, default=5.0)
    parser.add_argument("--credential-store", type=Path)
    parser.add_argument("--ca", type=Path)
    parser.add_argument("--cert", type=Path)
    parser.add_argument("--key", type=Path)
    parser.add_argument("--server-name")
    parser.add_argument("--device-width", type=int, default=1440)
    parser.add_argument("--device-height", type=int, default=3200)
    parser.add_argument("--rotation", type=int, choices=(0, 90, 180, 270), default=0,
                        help="clockwise display rotation in degrees")
    parser.add_argument("--crop-left", type=int, default=0)
    parser.add_argument("--crop-top", type=int, default=0)
    parser.add_argument("--crop-right", type=int)
    parser.add_argument("--crop-bottom", type=int)
    args = parser.parse_args(argv)
    tls_files = (args.ca, args.cert, args.key, args.server_name)
    if args.credential_store is not None:
        if any(value is not None for value in tls_files):
            parser.error("--credential-store cannot be combined with TLS file arguments")
    elif not all(value is not None for value in tls_files):
        parser.error(
            "use --credential-store, or provide --ca, --cert, --key, and --server-name"
        )
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    return args


def build_mapper(args: argparse.Namespace, info: dict[str, int | str]) -> PixelMapper:
    return PixelMapper(
        device_width=args.device_width,
        device_height=args.device_height,
        logical_max_x=int(info["max_x"]),
        logical_max_y=int(info["max_y"]),
        rotation=args.rotation,
        crop=Crop(
            left=args.crop_left,
            top=args.crop_top,
            right=args.crop_right,
            bottom=args.crop_bottom,
        ),
    )


def main() -> int:
    args = parse_args()

    client = connect(args)
    try:
        info = parse_info(client.call(CMD_INFO))
        print_info(info)
        mapper = build_mapper(args, info)
        client.call(CMD_CREATE)
        width, height = mapper.display_size
        print(f"created; pixel space={width}x{height}, commands: "
              "down|move|up ID X Y, info, destroy, quit")
        for line in sys.stdin:
            fields = line.strip().split()
            if not fields:
                continue
            command = fields[0].lower()
            if command == "quit":
                break
            if command == "info":
                print_info(parse_info(client.call(CMD_INFO)))
            elif command in {"down", "move", "up"} and len(fields) == 4:
                action = {"down": ACTION_DOWN, "move": ACTION_MOVE, "up": ACTION_UP}[command]
                pixel_x, pixel_y = int(fields[2]), int(fields[3])
                logical_x, logical_y = mapper.map_pixel(pixel_x, pixel_y)
                payload = TOUCH.pack(action, int(fields[1]), logical_x, logical_y, 0)
                client.call(CMD_TOUCH, payload)
                print(f"{command} id={fields[1]} pixel=({pixel_x},{pixel_y}) "
                      f"logical=({logical_x},{logical_y})")
            elif command == "destroy":
                client.call(CMD_DESTROY)
            else:
                print("usage: down|move|up ID X Y, info, destroy, quit", file=sys.stderr)
    finally:
        client.sock.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
