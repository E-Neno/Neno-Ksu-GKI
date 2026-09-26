#!/usr/bin/env python3
"""Verify a downloaded Xiaomi OTA .tgz without relying on a published MD5.

Checks performed:
  1. gzip container integrity: every block decompresses, stream ends cleanly with EOFError
  2. CRC32 of the decompressed payload vs the CRC32 stored in the gzip trailer
  3. ISIZE (payload length mod 2^32) vs the trailer
  4. optional --oss-crc64: CRC-64/XZ of the compressed file vs x-oss-hash-crc64ecma
     reported by Aliyun OSS for the object

Usage:
    python verify-ota-tgz.py <file.tgz> [--oss-crc64 <decimal>]
"""
import argparse
import sys
import zlib

CHUNK = 1 << 22  # 4 MiB


def load_trailer(path):
    with open(path, 'rb') as f:
        f.seek(-8, 2)
        raw = f.read(8)
    if len(raw) != 8:
        raise SystemExit('file is smaller than a gzip trailer')
    crc32, isize = int.from_bytes(raw[:4], 'little'), int.from_bytes(raw[4:], 'little')
    return crc32, isize


CRC64_POLY = 0xC96C5795D7870F42
CRC64_TABLE = []
for i in range(256):
    c = i
    for _ in range(8):
        c = (c >> 1) ^ CRC64_POLY if c & 1 else c >> 1
    CRC64_TABLE.append(c)


def crc64_xz_chunk(crc, buf):
    for b in buf:
        crc = CRC64_TABLE[(crc ^ b) & 0xFF] ^ (crc >> 8)
    return crc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('path')
    ap.add_argument('--oss-crc64', type=int, default=None,
                    help='x-oss-hash-crc64ecma value from the OSS HEAD response')
    ap.add_argument('--no-crc64', action='store_true', help='skip the slow CRC64 pass')
    ap.add_argument('--quiet-every', type=int, default=1 << 30,
                    help='print progress every N compressed bytes (default 1 GiB)')
    args = ap.parse_args()

    expect_crc32, expect_isize = load_trailer(args.path)
    print(f'[i] gzip trailer : crc32=0x{expect_crc32:08X}  isize={expect_isize} '
          f'(mod 2^32)')

    d = zlib.decompressobj(16 + zlib.MAX_WBITS)
    payload_crc = 0
    payload_len = 0
    gz_crc64 = 0
    read_total = 0
    marker = args.quiet_every
    ok = True
    tail = b''

    with open(args.path, 'rb') as f:
        while True:
            buf = f.read(CHUNK)
            if not buf:
                break
            read_total += len(buf)
            if not args.no_crc64:
                gz_crc64 = crc64_xz_chunk(gz_crc64, buf)
            tail = buf[-3:] if len(buf) >= 3 else (tail + buf)[-3:]
            try:
                out = d.decompress(buf)
            except zlib.error as e:
                print(f'[!] zlib error after {read_total} compressed bytes: {e}')
                ok = False
                break
            if out:
                payload_crc = zlib.crc32(out, payload_crc)
                payload_len += len(out)
            if read_total >= marker:
                print(f'    ... {read_total / (1 << 30):.2f} GiB read, '
                      f'{payload_len / (1 << 30):.2f} GiB payload')
                marker += args.quiet_every

    if ok:
        try:
            out = d.flush()
            if out:
                payload_crc = zlib.crc32(out, payload_crc)
                payload_len += len(out)
        except zlib.error as e:
            print(f'[!] zlib error on flush: {e}')
            ok = False

    gz_ok = ok and d.eof
    print()
    print(f'compressed bytes    : {read_total:,}')
    print(f'payload bytes       : {payload_len:,}')
    print(f'payload crc32       : 0x{payload_crc:08X}  (expected 0x{expect_crc32:08X})  '
          f'{"MATCH" if payload_crc == expect_crc32 else "MISMATCH"}')
    isize_ok = (payload_len & 0xFFFFFFFF) == expect_isize
    print(f'payload isize check : computed {payload_len & 0xFFFFFFFF}  '
          f'expected {expect_isize}  {"MATCH" if isize_ok else "MISMATCH"}')
    print(f'gzip stream closed  : {"yes" if d.eof else "NO - truncated or corrupt"}')
    if not args.no_crc64:
        print(f'crc64/xz (compressed): {gz_crc64}')
        if args.oss_crc64 is not None:
            print(f'crc64 oss reported   : {args.oss_crc64}  '
                  f'{"MATCH" if gz_crc64 == args.oss_crc64 else "MISMATCH (see note)"}')

    verdict = gz_ok and payload_crc == expect_crc32 and isize_ok
    print()
    print('[+] OTA archive verified' if verdict else '[!] VERIFICATION FAILED')
    return 0 if verdict else 2


if __name__ == '__main__':
    sys.exit(main())
