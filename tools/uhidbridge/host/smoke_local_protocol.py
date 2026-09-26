#!/usr/bin/env python3
import socket
import struct

HEADER = struct.Struct("!4sHHIIi")


def read_exact(sock, size):
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            raise RuntimeError("bridge closed")
        data.extend(chunk)
    return bytes(data)


def call(sock, request, command, payload=b""):
    sock.sendall(HEADER.pack(b"UHB1", 1, command, request, len(payload), 0) + payload)
    header = read_exact(sock, HEADER.size)
    magic, version, response_command, response_request, length, status = HEADER.unpack(header)
    assert (magic, version, response_command, response_request) == (b"UHB1", 1, command, request)
    body = read_exact(sock, length)
    assert status == 0, status
    return body


with socket.create_connection(("127.0.0.1", 28777)) as connection:
    print("INFO", len(call(connection, 1, 2)))
    print("CREATE", call(connection, 2, 3))
    print("DOWN", call(connection, 3, 4, struct.pack("!BBHHH", 1, 0, 720, 1600, 0)))
    print("MOVE", call(connection, 4, 4, struct.pack("!BBHHH", 2, 0, 740, 1600, 0)))
    print("UP", call(connection, 5, 4, struct.pack("!BBHHH", 3, 0, 740, 1600, 0)))
    print("DESTROY", call(connection, 6, 5))
