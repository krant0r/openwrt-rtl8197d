#!/usr/bin/env python3
"""
Build the OpenWrt images for the MouseBOOT v4 and v5 bootloaders of the 16 MiB
Beeline Smart Box One. Format of v4 verified by disassembling MouseBOOT v4-20261218-1126 and by
running it in an emulator, format of v5 taken from its source code.

v4, offsets from the start of the "firmware" partition, 0x50000 in flash:
  0x000000  MBF1 header, 64 bytes: offsets, lengths and CRC32 of kernel and rootfs
  0x010000  16-byte header: "cr6b", entry 0x80600000, flash address 0x30000, length
            mouseboot-stub.S, part 1 of the kernel
  0x19ff00  MD5 record for /etc/init.d/fwcheck
  0x1a0000  SquashFS, MouseBOOT accepts no other place
  behind    part 2 of the kernel, on the next 64 KiB
  behind    0xdeadc0de, the start of the overlay

The "kernel" of the MBF1 header covers everything up to the overlay, so MouseBOOT
checks and loads both parts. It takes at most 10 MiB.

v5, one piece of the kernel, because it may be behind the rootfs:
  0x000000  MBF1 header, 0xff up to the MD5 record
  0x16ff00  MD5 record for /etc/init.d/fwcheck
  0x170000  SquashFS, MouseBOOT accepts no other place, and no overlap with the kernel
  behind    16-byte "cr6b" header, mouseboot-stub.S, kernel, on the next 64 KiB
  behind    0xdeadc0de, the start of the overlay
The length of the kernel never ends on 64 KiB. sysupgrade of 0.0.7 and older, which
knows only v4, therefore refuses the file.

Two files: the plain image for sysupgrade, and the same with the 32-byte MBP1 header
for the update page of MouseBOOT (partition 3), or "-" for no such file.
"""
import hashlib
import struct
import sys
import zlib

LOAD = 0x80600000
KERNEL_OFF = 0x10000
# Size of the partition, largest image, place of the rootfs
LAYOUT = {"v4": (0xfb0000, 0xf00000, 0x1a0000), "v5": (0xf50000, 0xf50000, 0x170000)}
MAX_KERNEL_LEN = 0xa00000
SUM_SIZE = 0x100
BLOCK = 0x10000
TABLE = 0x100
CODE = 0x200          # part 1 of the kernel, from the "cr6b" header
MIN_OVERLAY = 5 * BLOCK


def pad(data, size, fill=b"\0"):
    return data + fill * (-len(data) % size)


def ram(offset, start=KERNEL_OFF):
    """Address of a byte of the image after MouseBOOT has loaded it."""
    return LOAD + offset - start - 16


def report(image, kernel2_off, data_off, fw_size):
    print(f"MouseBOOT image: {len(image)} bytes, kernel2 at {kernel2_off:#x}, overlay at {data_off:#x}, {fw_size - data_off} bytes")


def main():
    if len(sys.argv) != 8 or sys.argv[7] not in LAYOUT:
        sys.exit(f"Usage: {sys.argv[0]} <kernel_with_dtb> <entry_hex> <stub.bin> <rootfs_squashfs> <sysupgrade.bin> <factory.mbp|-> <v4|v5>")
    v5 = sys.argv[7] == "v5"
    fw_size, image_max, rootfs_off = LAYOUT[sys.argv[7]]
    kernel = open(sys.argv[1], "rb").read()
    entry = int(sys.argv[2], 0)
    stub = open(sys.argv[3], "rb").read()
    rootfs = open(sys.argv[4], "rb").read()

    if len(stub) > TABLE:
        sys.exit("ERROR: the stub is too long")
    kernel2_off = rootfs_off + len(pad(rootfs, BLOCK))
    kernel = pad(kernel, 4)
    if v5:
        kernel_off = kernel2_off
        # The stub joins two parts, here they are neighbours. MouseBOOT does not
        # load the last 2 bytes.
        kernel += b"\0" * 4
        if (CODE + len(kernel)) % BLOCK == 0:
            kernel += b"\0" * 4
        part2 = 4
        part1 = len(kernel) - part2
        source2 = kernel_off + CODE + part1
        kernel_end = source2 + part2
    else:
        kernel_off = KERNEL_OFF
        part1 = rootfs_off - SUM_SIZE - KERNEL_OFF - CODE
        if len(kernel) <= part1:
            kernel += b"\0" * (part1 + 4 - len(kernel))
        part2 = len(kernel) - part1
        source2 = kernel2_off
        kernel_end = kernel2_off + part2 + (-part2 % BLOCK)
    data_off = kernel_end + (-kernel_end % BLOCK)

    # Addresses of the partitions in the device tree at the end of the kernel
    for value, new in ((0xa5a50001, kernel2_off - rootfs_off), (0xa5a50002, kernel2_off),
                       (0xa5a50003, data_off - kernel2_off), (0xa5a50004, data_off),
                       (0xa5a50005, fw_size - data_off)):
        old = struct.pack(">I", value)
        if kernel.count(old) != 1:
            sys.exit(f"ERROR: {value:#x} is {kernel.count(old)} times in the kernel instead of once")
        kernel = kernel.replace(old, struct.pack(">I", new))

    if fw_size - data_off < MIN_OVERLAY or data_off + 4 > image_max or kernel_end - kernel_off > MAX_KERNEL_LEN:
        sys.exit(f"ERROR: image too large ({data_off} bytes)")

    # The parts are copied upwards: no source may be overwritten before it is read
    table = (ram(kernel_off + CODE, kernel_off), entry, part1, ram(source2, kernel_off), entry + part1, part2, entry)
    if entry < table[0] + part1 or table[3] < entry + part1 < table[3] + part2 or \
            (table[3] >= entry and table[3] < entry + part1):
        sys.exit("ERROR: the parts of the kernel overlap in RAM")

    head = struct.pack(">4sIII", b"cr6b", LOAD, 0x30000, kernel_end - kernel_off - 16)
    head += stub + b"\0" * (TABLE - len(stub)) + struct.pack(">7I", *table)
    head += b"\0" * (CODE - len(head))
    image = bytearray(b"\xff" * KERNEL_OFF)
    if v5:
        image += b"\xff" * (rootfs_off - SUM_SIZE - KERNEL_OFF)
        image += b"\0" * SUM_SIZE + pad(rootfs, BLOCK, b"\xff") + pad(head + kernel, BLOCK, b"\xff")
    else:
        image += head + kernel[:part1]
        image += b"\0" * SUM_SIZE + pad(rootfs, BLOCK, b"\xff") + pad(kernel[part1:], BLOCK)
    assert len(image) == data_off

    def md5(start, end):
        return hashlib.md5(image[start:end]).hexdigest()

    # From 0x10000 up to this record, rootfs in blocks of 4 KiB, the part behind it in blocks of 64 KiB
    record_at = rootfs_off - SUM_SIZE
    r_blocks = (len(rootfs) + 0xfff) // 0x1000
    record = "FWSUM2 %s %d %s %d %s\n" % (
        md5(KERNEL_OFF, record_at), r_blocks, md5(rootfs_off, rootfs_off + r_blocks * 0x1000),
        (data_off - kernel2_off) // BLOCK, md5(kernel2_off, data_off))
    image[record_at:record_at + len(record)] = record.encode()

    head = struct.pack(">4sHHIIIIII8sIIIII", b"MBF1", 1, 0, kernel_off, kernel_end - kernel_off,
                       zlib.crc32(image[kernel_off:kernel_end]), rootfs_off, kernel2_off - rootfs_off,
                       zlib.crc32(image[rootfs_off:kernel2_off]), b"S1010", 1, 0, 0, 0, 0)
    head += struct.pack(">I", zlib.crc32(head))
    image[:len(head)] = head
    image += struct.pack(">I", 0xdeadc0de)
    open(sys.argv[5], "wb").write(image)

    if sys.argv[6] == "-":
        return report(image, kernel2_off, data_off, fw_size)
    head = struct.pack(">4sHHIIII4s", b"MBP1", 1, 32, 3 << 24, 0x50000, len(image), zlib.crc32(image), b"S101")
    open(sys.argv[6], "wb").write(head + struct.pack(">I", zlib.crc32(head)) + image)
    report(image, kernel2_off, data_off, fw_size)


if __name__ == "__main__":
    main()
