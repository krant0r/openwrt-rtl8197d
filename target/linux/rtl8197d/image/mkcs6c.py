#!/usr/bin/env python3
"""Build a Realtek bootloader cs6c firmware image for RTL8197D (16 MiB SPI-NOR, burnAddr 0x10000)."""
import struct
import sys

BURN_ADDR = 0x00010000
FLASH_SIZE = 0x01000000  # 16 MiB

def main():
    if len(sys.argv) != 5:
        sys.exit(f"Usage: {sys.argv[0]} <vmlinuz.bin> <entry_hex> <rootfs.squashfs> <out.bin>")
    kernel = open(sys.argv[1], "rb").read()
    entry = int(sys.argv[2], 16)
    rootfs = open(sys.argv[3], "rb").read()
    out_path = sys.argv[4]

    # Align squashfs on a 4 KiB flash boundary (16-byte cs6c header + kernel + pad)
    pad_len = (-(16 + len(kernel))) % 0x1000
    body = kernel + (b"\x00" * pad_len) + rootfs
    if len(body) % 2:
        body += b"\x00"

    # Realtek 16-bit big-endian checksum over body + csum == 0 (mod 0x10000)
    words = struct.unpack(f">{len(body)//2}H", body)
    csum = (-sum(words)) & 0xFFFF
    payload = body + struct.pack(">H", csum)

    hdr = struct.pack(">4sIII", b"cs6c", entry, BURN_ADDR, len(payload))
    img = hdr + payload

    if BURN_ADDR + len(img) > FLASH_SIZE:
        sys.exit(f"ERROR: Image too large ({len(img)} B > {FLASH_SIZE - BURN_ADDR} B)")

    open(out_path, "wb").write(img)
    print(f"mkcs6c: {out_path} ({len(img)} B, entry={entry:#x}, burn={BURN_ADDR:#x}, free={FLASH_SIZE - BURN_ADDR - len(img)} B)")

if __name__ == "__main__":
    main()
