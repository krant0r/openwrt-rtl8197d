#!/usr/bin/env python3
"""Build a Sercomm Dual-Image (Ser\0) + Realtek cs6c firmware image for Beeline Smart Box One (/dev/mtd4 @ 0x3d0000, size 0xbc0000)."""
import hashlib
import struct
import sys
import zlib

MTD4_BASE = 0x003D0000
MTD4_SIZE = 0x00BC0000
ERASE_SIZE = 0x10000
IMG0_OFF = 0x100
PID_OFF = 0x80  # inside the 256-byte Ser\0 header, never touched by JFFS2 overlay
JFFS2_EOF_MARKER = b"\xde\xad\xc0\xde"


def main():
    if len(sys.argv) != 5:
        sys.exit(f"Usage: {sys.argv[0]} <vmlinuz-dtb.bin> <entry_hex> <rootfs.squashfs> <out.bin>")

    kernel = open(sys.argv[1], "rb").read()
    entry = int(sys.argv[2], 16)
    rootfs = open(sys.argv[3], "rb").read()
    out_path = sys.argv[4]

    if rootfs[:4] != b"hsqs":
        sys.exit(f"ERROR: rootfs does not start with SquashFS magic 'hsqs' (got {rootfs[:4]!r})")

    # Build Realtek cs6c kernel section (16-byte BE header + kernel + 2-byte BE checksum)
    # Note: cs6c (not cr6c) skips Sercomm Boot F.0.0.3 hardcoded 0x00570000 rootfs check!
    kbody = kernel + (b"\x00" if len(kernel) % 2 else b"")
    words = struct.unpack(f">{len(kbody)//2}H", kbody)
    csum = (-sum(words)) & 0xFFFF
    kpayload = kbody + struct.pack(">H", csum)
    # Verify 16-bit BE sum == 0 mod 0x10000
    assert (sum(struct.unpack(f">{len(kpayload)//2}H", kpayload)) & 0xFFFF) == 0
    img0 = struct.pack(">4sIII", b"cs6c", entry, 0x00020000, len(kpayload)) + kpayload

    # Align img1 (SquashFS rootfs) to next 64 KiB eraseblock boundary
    img1_off = ((IMG0_OFF + len(img0) + ERASE_SIZE - 1) // ERASE_SIZE) * ERASE_SIZE
    img0_addr = MTD4_BASE + IMG0_OFF
    img1_addr = MTD4_BASE + img1_off

    img0_crc = zlib.crc32(img0) & 0xFFFFFFFF
    img1_crc = zlib.crc32(rootfs) & 0xFFFFFFFF

    # Build 256-byte Ser\0 header (img1 CRC32 covers exact SquashFS length)
    hdr = bytearray(IMG0_OFF)
    struct.pack_into("<4sIII", hdr, 0x00, b"Ser\x00", MTD4_BASE + PID_OFF, 0, 2)
    struct.pack_into("<III", hdr, 0x10, img0_addr, len(img0), img0_crc)
    struct.pack_into("<III", hdr, 0x28, img1_addr, len(rootfs), img1_crc)
    # Place Sercomm dbSign "eRcOmM" at PID_OFF + 8 (checked by Sercomm Boot F.0.0.3)
    hdr[PID_OFF + 8 : PID_OFF + 14] = b"eRcOmM"
    # Store standard CRC32 over header tail (printed by bootloader as crc32_head_src)
    hdr_crc = zlib.crc32(hdr[0x0C:]) & 0xFFFFFFFF
    struct.pack_into("<I", hdr, 0x08, hdr_crc)

    pad = b"\xff" * (img1_off - (IMG0_OFF + len(img0)))

    # Append standard OpenWrt 0xdeadc0de JFFS2 EOF marker on the next 64 KiB boundary
    # after SquashFS so fstools cleanly formats rootfs_data on first boot.
    rootfs_end = img1_off + len(rootfs)
    jffs2_off = ((rootfs_end + ERASE_SIZE - 1) // ERASE_SIZE) * ERASE_SIZE
    eof_pad = b"\xff" * (jffs2_off - rootfs_end)

    image = bytes(hdr) + img0 + pad + rootfs + eof_pad + JFFS2_EOF_MARKER

    # Leave at least 5 eraseblocks (320 KiB) for JFFS2 rootfs_data overlay
    jffs2_avail = MTD4_SIZE - jffs2_off
    if jffs2_avail < 5 * ERASE_SIZE:
        sys.exit(f"ERROR: image too large (jffs2_avail={jffs2_avail} B < {5 * ERASE_SIZE} B)")

    open(out_path, "wb").write(image)
    sha = hashlib.sha256(image).hexdigest()
    print(
        f"mksercomm: {out_path}\n"
        f"  total={len(image)} B ({len(image)/1048576:.2f} MiB), jffs2_off={jffs2_off:#x}, jffs2_avail={jffs2_avail} B ({jffs2_avail/1048576:.2f} MiB)\n"
        f"  pid_addr={MTD4_BASE+PID_OFF:#010x} (dbSign @ {MTD4_BASE+PID_OFF+8:#010x} = eRcOmM)\n"
        f"  img0 (cs6c): addr={img0_addr:#010x} len={len(img0):#x} entry={entry:#010x} crc32={img0_crc:#010x}\n"
        f"  img1 (hsqs): addr={img1_addr:#010x} len={len(rootfs):#x} off={img1_off:#x} crc32={img1_crc:#010x}\n"
        f"  jffs2_eof: 0xdeadc0de @ mtd4+{jffs2_off:#x} (flash {MTD4_BASE+jffs2_off:#010x})\n"
        f"  sha256={sha}"
    )


if __name__ == "__main__":
    main()
