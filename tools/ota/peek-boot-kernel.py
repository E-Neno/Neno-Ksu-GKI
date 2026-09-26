#!/usr/bin/env python3
"""Pull the kernel release string out of an Android boot image.

boot.img v2 layout:
    header  : magic ANDROID! , kernel_size @0x08 , ramdisk_size @0x0C , page_size @0x24
    v3/v4   : kernel_size is a 32-bit field too; page_size @0x24 as well
    payload : kernel at page_size, ramdisk right after the kernel

We locate the kernel payload, then scan for the kernel's own version banner and a
few build-identity strings.

Usage: python peek-boot-kernel.py <boot.img> [--config <path to extract ikconfig>]
"""
import argparse
import re
import sys
import zlib

BOOT_MAGIC = b'ANDROID!'


def read_header(f):
    f.seek(0)
    head = f.read(0x1000)
    if head[:8] != BOOT_MAGIC:
        raise SystemExit('not an Android boot image (no ANDROID! magic)')
    kernel_size = int.from_bytes(head[0x08:0x0C], 'little')
    ramdisk_size = int.from_bytes(head[0x0C:0x10], 'little')
    page_size = int.from_bytes(head[0x24:0x28], 'little') or 2048
    os_version = int.from_bytes(head[0x2C:0x30], 'little')
    name = head[0x30:0x40].split(b'\x00')[0].decode('ascii', 'replace')
    cmdline = head[0x40:0x240].split(b'\x00')[0].decode('ascii', 'replace')
    return kernel_size, ramdisk_size, page_size, os_version, name, cmdline


def scan(f, start, length, patterns):
    """Stream the region and return {pattern: [offsets]} for the first N hits."""
    hits = {p: [] for p in patterns}
    f.seek(start)
    remain = length
    window = b''
    base = start
    while remain > 0:
        chunk = f.read(min(1 << 22, remain))
        if not chunk:
            break
        remain -= len(chunk)
        buf = window + chunk
        for p in patterns:
            pb = p.encode()
            idx = 0
            while len(hits[p]) < 6:
                i = buf.find(pb, idx)
                if i < 0:
                    break
                hits[p].append(base - len(window) + i)
                idx = i + 1
        window = buf[-64:]
        base += len(chunk)
    return hits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('--config', help='write the embedded IKCONFIG gzip blob here')
    args = ap.parse_args()

    with open(args.image, 'rb') as f:
        kernel_size, ramdisk_size, page_size, os_version, name, cmdline = read_header(f)
        print(f'image         : {args.image}')
        print(f'magic         : ANDROID!')
        print(f'board name    : {name!r}')
        print(f'header os_ver : 0x{os_version:08x}')
        print(f'page size     : {page_size}')
        print(f'kernel_size   : {kernel_size:,}')
        print(f'ramdisk_size  : {ramdisk_size:,}')
        print(f'cmdline       : {cmdline!r}')

        koff = page_size
        if kernel_size <= 0:
            # v3 recovery images sometimes carry kernel_size 0; fall back to scanning a window
            print('[!] kernel_size is 0, scanning the first 64 MiB instead')
            kernel_size = 64 << 20

        hits = scan(f, koff, kernel_size, ['Linux version ', '6.6.', 'SMP PREEMPT', 'gcc version'])
        print()
        print('kernel version banner:')
        for off in hits['Linux version '][:3]:
            f.seek(off)
            s = f.read(320)
            txt = s.split(b'\x00')[0].decode('ascii', 'replace')
            print(f'  @0x{off:x}  {txt.strip()}')

        if not hits['Linux version ']:
            # try a looser form: "Linux version" may be split by a NUL-free but odd encoding
            for off in hits['6.6.'][:6]:
                f.seek(max(0, off - 40))
                s = f.read(200)
                txt = s.split(b'\x00')[0].decode('ascii', 'replace')
                if '6.6.' in txt:
                    print(f'  @0x{off:x}  ...{txt.strip()}')

        print()
        print(f'literal "Linux version " occurrences : {len(hits["Linux version "])}')
        print(f'literal "6.6." occurrences            : {len(hits["6.6."])} (first 6 shown)')

        if args.config:
            blob = b'\x1f\x8b\x08'
            f.seek(koff)
            remain = kernel_size
            found = None
            window = b''
            base = koff
            while remain > 0:
                chunk = f.read(min(1 << 22, remain))
                if not chunk:
                    break
                remain -= len(chunk)
                buf = window + chunk
                i = buf.find(blob)
                while i >= 0:
                    cand = buf[i:]
                    try:
                        d = zlib.decompressobj(16 + zlib.MAX_WBITS)
                        out = d.decompress(cand[:64 << 10])
                        if b'CONFIG_' in out:
                            found = (base - len(window) + i, out)
                            break
                    except zlib.error:
                        pass
                    i = buf.find(blob, i + 1)
                if found:
                    break
                window = buf[-64:]
                base += len(chunk)
            if found:
                off, out = found
                with open(args.config, 'wb') as cf:
                    cf.write(out)
                print(f'\n[+] IKCONFIG gzip blob @0x{off:x}, {len(out):,} bytes -> {args.config}')
            else:
                print('\n[!] no embedded IKCONFIG found')


if __name__ == '__main__':
    sys.exit(main())
