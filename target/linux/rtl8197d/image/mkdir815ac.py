#!/usr/bin/env python3
"""
Build transitional (factory) OpenWrt image for flashing from D-Link DIR-815/AC
Web UI on 16 MiB Beeline Smart Box One (RTL8197DL + D-Link/Realtek bootloader).

Format verified by disassembling /lib/libdhal.so (check_firmware_in_buffer,
fw_is_placed_on_mtd, update_firmware_from_buffer) and /sbin/fw_update from
official 2017.11.14-14.56_DIR_815AC_3.0.1_release.bin:
  1. Realtek 16-byte header: magic='cr6b', startAddr=entry, burnAddr=0x00030000, len=body_len
     The D-Link bootloader compares all four bytes with 'cr6b' (check_image_header) and
     refuses to start 'cs6c' images, although the web UI and its recovery page flash them.
  2. Kernel (vmlinuz + dir815ac DTB with firmware @ 0x30000..0x1000000), padded to 64 KiB;
     the last 256 bytes of the padding hold the MD5 record read by /etc/init.d/fwcheck
  3. SquashFS rootfs + 0xdeadc0de JFFS2 EOF marker (padded to even length)
  4. Realtek 16-bit big-endian checksum so sum(u16_be(body)) & 0xffff == 0
  5. 20-byte D-Link DIR-815/AC signature trailer:
       MD5(bytes.fromhex("ae6e179b5ad6432faee0d726332604f5") + payload) + 0x00c0ffee
"""
import hashlib
import struct
import sys

DLINK_DIR815AC_KEY = bytes.fromhex("ae6e179b5ad6432faee0d726332604f5")
DLINK_MAGIC_END = struct.pack(">I", 0x00c0ffee)
BURN_ADDR = 0x00030000
SUM_SIZE = 0x100
ROOTFS_BLOCK = 0x1000
MAX_MTD_LINUX_16MB = 0x00fd0000  # 16 MiB - 0x30000 = 16,580,608 bytes

def main():
    if len(sys.argv) != 5:
        print(f"Usage: {sys.argv[0]} <kernel_with_dtb> <entry_hex> <rootfs_squashfs> <out.bin>", file=sys.stderr)
        sys.exit(1)

    kernel = open(sys.argv[1], "rb").read()
    entry = int(sys.argv[2], 0)
    rootfs = open(sys.argv[3], "rb").read()
    out_path = sys.argv[4]

    # Align kernel end (relative to start of cs6c image, i.e. 16 + len(kernel)) to 64 KiB
    # and keep the last 256 bytes of the padding for the checksum record
    k_padded_end = (16 + len(kernel) + SUM_SIZE + 0xffff) & ~0xffff
    k_pad = k_padded_end - (16 + len(kernel))

    # SquashFS + 64 KiB align + 0xdeadc0de JFFS2 EOF marker
    r_pad = ((len(rootfs) + 0xffff) & ~0xffff) - len(rootfs)
    body = bytearray(kernel + b"\x00" * k_pad + rootfs + b"\xff" * r_pad + struct.pack(">I", 0xdeadc0de))
    if len(body) % 2:
        body.append(0)

    # MD5 record for /etc/init.d/fwcheck; the rootfs sum covers whole 4 KiB blocks
    hdr = struct.pack(">4sIII", b"cr6b", entry, BURN_ADDR, len(body) + 2)
    r_blocks = (len(rootfs) + ROOTFS_BLOCK - 1) // ROOTFS_BLOCK
    r_start = k_padded_end - 16
    s_start = r_start - SUM_SIZE
    record = "FWSUM1 %s %d %s\n" % (
        hashlib.md5(hdr + body[:s_start]).hexdigest(), r_blocks,
        hashlib.md5(body[r_start:r_start + r_blocks * ROOTFS_BLOCK]).hexdigest())
    body[s_start:s_start + len(record)] = record.encode()

    # Realtek 16-bit big-endian checksum over body + 2-byte csum == 0 mod 65536
    s = sum(struct.unpack(f">{len(body)//2}H", body)) & 0xffff
    csum = (-s) & 0xffff
    body += struct.pack(">H", csum)

    assert len(body) == struct.unpack_from(">I", hdr, 12)[0]
    payload = hdr + bytes(body)

    digest = hashlib.md5(DLINK_DIR815AC_KEY + payload).digest()
    final = payload + digest + DLINK_MAGIC_END

    # Leave at least 5 eraseblocks for the JFFS2 overlay, like mksercomm.py: without them
    # OpenWrt starts with a rootfs in RAM and forgets every setting
    overlay = MAX_MTD_LINUX_16MB - (k_padded_end + len(rootfs) + r_pad)
    if overlay < 5 * 0x10000:
        sys.exit(f"ERROR: image too large ({overlay} bytes left for the overlay, need {5 * 0x10000})")
    open(out_path, "wb").write(final)
    print(f"Wrote {out_path}: {len(final)} bytes (cr6b @ {hex(BURN_ADDR)}, entry={hex(entry)}, hsqs={hex(k_padded_end)}, md5={digest.hex()})")

if __name__ == "__main__":
    main()
