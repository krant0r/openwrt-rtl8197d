#!/usr/bin/env python3
"""
Build the OpenWrt images for the MouseBOOT v4 bootloader of the 16 MiB Beeline
Smart Box One. Format verified by disassembling MouseBOOT v4-20261218-1126 and by
running it in an emulator.

Offsets from the start of the "firmware" partition, 0x50000 in flash:
  0x000000  MBF1 header, 64 bytes: offsets, lengths and CRC32 of kernel and rootfs
  0x010000  16-byte header: "cr6b", entry 0x80600000, flash address 0x30000, length
            mouseboot-stub.S, part 1 of the kernel
  0x19ff00  MD5 record for /etc/init.d/fwcheck
  0x1a0000  SquashFS, MouseBOOT accepts no other place
  behind    part 2 of the kernel, on the next 64 KiB
  behind    0xdeadc0de, the start of the overlay

The "kernel" of the MBF1 header covers everything up to the overlay, so MouseBOOT
checks and loads both parts. It takes at most 10 MiB.

Two files: the plain image for sysupgrade, and the same with the 32-byte MBP1 header
for the update page of MouseBOOT (partition 3).
"""
import hashlib
import struct
import sys
import zlib

LOAD = 0x80600000
FW_SIZE = 0xfb0000
MBP_MAX = 0xf00000
KERNEL_OFF = 0x10000
ROOTFS_OFF = 0x1a0000
MAX_KERNEL_LEN = 0xa00000
SUM_SIZE = 0x100
BLOCK = 0x10000
TABLE = 0x100
CODE = 0x200          # part 1 of the kernel, from the "cr6b" header
MIN_OVERLAY = 5 * BLOCK


def pad(data, size, fill=b"\0"):
    return data + fill * (-len(data) % size)


def ram(offset):
    """Address of a byte of the image after MouseBOOT has loaded it."""
    return LOAD + offset - KERNEL_OFF - 16


def main():
    if len(sys.argv) != 7:
        sys.exit(f"Usage: {sys.argv[0]} <kernel_with_dtb> <entry_hex> <stub.bin> <rootfs_squashfs> <sysupgrade.bin> <factory.mbp>")
    kernel = open(sys.argv[1], "rb").read()
    entry = int(sys.argv[2], 0)
    stub = open(sys.argv[3], "rb").read()
    rootfs = open(sys.argv[4], "rb").read()

    if len(stub) > TABLE:
        sys.exit("ERROR: the stub is too long")
    part1 = ROOTFS_OFF - SUM_SIZE - KERNEL_OFF - CODE
    if len(kernel) <= part1:
        kernel += b"\0" * (part1 + 4 - len(kernel))
    kernel = pad(kernel, 4)
    part2 = len(kernel) - part1

    kernel2_off = ROOTFS_OFF + len(pad(rootfs, BLOCK))
    data_off = kernel2_off + part2 + (-part2 % BLOCK)

    # Addresses of the partitions in the device tree at the end of the kernel
    for value, new in ((0xa5a50001, kernel2_off - ROOTFS_OFF), (0xa5a50002, kernel2_off),
                       (0xa5a50003, data_off - kernel2_off), (0xa5a50004, data_off),
                       (0xa5a50005, FW_SIZE - data_off)):
        old = struct.pack(">I", value)
        if kernel.count(old) != 1:
            sys.exit(f"ERROR: {value:#x} is {kernel.count(old)} times in the kernel instead of once")
        kernel = kernel.replace(old, struct.pack(">I", new))

    if FW_SIZE - data_off < MIN_OVERLAY or data_off + 4 > MBP_MAX or data_off - KERNEL_OFF > MAX_KERNEL_LEN:
        sys.exit(f"ERROR: image too large ({data_off} bytes)")

    # The parts are copied upwards: no source may be overwritten before it is read
    table = (ram(KERNEL_OFF + CODE), entry, part1, ram(kernel2_off), entry + part1, part2, entry)
    if entry < ram(ROOTFS_OFF) or ram(kernel2_off) < entry + part1:
        sys.exit("ERROR: the parts of the kernel overlap in RAM")

    image = bytearray(b"\xff" * KERNEL_OFF)
    image += struct.pack(">4sIII", b"cr6b", LOAD, 0x30000, data_off - KERNEL_OFF - 16)
    image += stub + b"\0" * (TABLE - len(stub)) + struct.pack(">7I", *table)
    image += b"\0" * (KERNEL_OFF + CODE - len(image)) + kernel[:part1]
    image += b"\0" * SUM_SIZE + pad(rootfs, BLOCK, b"\xff") + pad(kernel[part1:], BLOCK)
    assert len(image) == data_off

    def md5(start, end):
        return hashlib.md5(image[start:end]).hexdigest()

    # Part 1 from the "cr6b" header, rootfs in blocks of 4 KiB, part 2 in blocks of 64 KiB
    record_at = ROOTFS_OFF - SUM_SIZE
    r_blocks = (len(rootfs) + 0xfff) // 0x1000
    record = "FWSUM2 %s %d %s %d %s\n" % (
        md5(KERNEL_OFF, record_at), r_blocks, md5(ROOTFS_OFF, ROOTFS_OFF + r_blocks * 0x1000),
        (data_off - kernel2_off) // BLOCK, md5(kernel2_off, data_off))
    image[record_at:record_at + len(record)] = record.encode()

    head = struct.pack(">4sHHIIIIII8sIIIII", b"MBF1", 1, 0, KERNEL_OFF, data_off - KERNEL_OFF,
                       zlib.crc32(image[KERNEL_OFF:data_off]), ROOTFS_OFF, kernel2_off - ROOTFS_OFF,
                       zlib.crc32(image[ROOTFS_OFF:kernel2_off]), b"S1010", 1, 0, 0, 0, 0)
    head += struct.pack(">I", zlib.crc32(head))
    image[:len(head)] = head
    image += struct.pack(">I", 0xdeadc0de)
    open(sys.argv[5], "wb").write(image)

    head = struct.pack(">4sHHIIII4s", b"MBP1", 1, 32, 3 << 24, 0x50000, len(image), zlib.crc32(image), b"S101")
    open(sys.argv[6], "wb").write(head + struct.pack(">I", zlib.crc32(head)) + image)
    print(f"MouseBOOT image: {len(image)} bytes, kernel2 at {kernel2_off:#x}, overlay at {data_off:#x}, {FW_SIZE - data_off} bytes")


if __name__ == "__main__":
    main()
