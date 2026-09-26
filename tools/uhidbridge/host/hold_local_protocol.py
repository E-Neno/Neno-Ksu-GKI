import socket
import struct
import time

H = struct.Struct("!4sHHIIi")


def read_exact(s, n):
    b = bytearray()
    while len(b) < n:
        x = s.recv(n - len(b))
        if not x:
            raise RuntimeError("closed")
        b.extend(x)
    return bytes(b)


def call(s, req, cmd, payload=b""):
    s.sendall(H.pack(b"UHB1", 1, cmd, req, len(payload), 0) + payload)
    h = read_exact(s, H.size)
    body = read_exact(s, H.unpack(h)[4])
    if H.unpack(h)[5] != 0:
        raise RuntimeError(H.unpack(h)[5])
    return body


with socket.create_connection(("127.0.0.1", 28777)) as s:
    call(s, 1, 3)
    print("UHID device held for 10 seconds", flush=True)
    time.sleep(10)
    call(s, 2, 5)
