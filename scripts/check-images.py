#!/usr/bin/env python3
"""Check that built Smart Box One images match what the bootloaders accept."""
import hashlib
import struct
import sys
import zlib
from pathlib import Path


def fail(msg):
    sys.exit(f"ERROR: {msg}")


def sum16(data):
    if len(data) % 2:
        fail("odd length of checksummed data")
    return sum(struct.unpack(f">{len(data) // 2}H", data)) & 0xFFFF


def one(directory, suffix):
    found = sorted(directory.glob(f"*smartbox-one*{suffix}"))
    if len(found) != 1:
        fail(f"expected one *smartbox-one*{suffix}, found {len(found)}")
    return found[0].name, found[0].read_bytes()


def check_dlink(name, data):
    magic, entry, burn, length = struct.unpack_from(">4sIII", data)
    if magic != b"cr6b":
        fail(f"{name}: magic {magic!r}, the D-Link bootloader needs b'cr6b'")
    if burn != 0x30000:
        fail(f"{name}: burn address {burn:#x}")
    if len(data) != 16 + length + 20 or len(data) > 0xFD0000:
        fail(f"{name}: {len(data)} bytes, length field {length}")
    key = bytes.fromhex("ae6e179b5ad6432faee0d726332604f5")
    if data[-20:] != hashlib.md5(key + data[:-20]).digest() + bytes.fromhex("00c0ffee"):
        fail(f"{name}: bad web UI trailer")
    if sum16(data[16 : 16 + length]):
        fail(f"{name}: bad checksum")
    rootfs = next((o for o in range(0x10000, length, 0x10000) if data[o : o + 4] == b"hsqs"), 0)
    record = data[rootfs - 0x100 : rootfs].split(b"\n")[0].decode("latin-1").split()
    if len(record) != 4 or record[0] != "FWSUM1":
        fail(f"{name}: no checksum record for fwcheck")
    if hashlib.md5(data[: rootfs - 0x100]).hexdigest() != record[1]:
        fail(f"{name}: kernel does not match the checksum record")
    if hashlib.md5(data[rootfs : rootfs + int(record[2]) * 4096]).hexdigest() != record[3]:
        fail(f"{name}: rootfs does not match the checksum record")
    print(f"OK {name}: cr6b, entry {entry:#x}, {len(data)} bytes")


def check_sercomm(name, data):
    base = 0x3D0000
    if data[:4] != b"Ser\0":
        fail(f"{name}: no Ser\\0 header")
    if data[0x88:0x8E] != b"eRcOmM":
        fail(f"{name}: no dbSign")
    if struct.unpack_from("<I", data, 8)[0] != zlib.crc32(data[12:256]):
        fail(f"{name}: bad header CRC32")
    for off in (0x10, 0x28):
        addr, length, crc = struct.unpack_from("<III", data, off)
        if zlib.crc32(data[addr - base : addr - base + length]) != crc:
            fail(f"{name}: bad CRC32 of the part at {addr:#x}")
    magic, entry, _, length = struct.unpack_from(">4sIII", data, 0x100)
    if magic != b"cs6c" or sum16(data[0x110 : 0x110 + length]):
        fail(f"{name}: bad kernel section")
    if len(data) > 0xBC0000:
        fail(f"{name}: does not fit into the firmware partition")
    print(f"OK {name}: Ser\\0 + cs6c, entry {entry:#x}, {len(data)} bytes")


def check_mouseboot(name, data, page_name, page):
    """The same checks as in MouseBOOT v4 before it writes or starts an image."""
    if page[32:] != data:
        fail(f"{page_name}: not the same image as {name}")
    magic, version, size, part, offset, length, crc, model, head_crc = struct.unpack_from(">4sHHIIII4sI", page)
    if (magic, version, size, part, offset, model) != (b"MBP1", 1, 32, 3 << 24, 0x50000, b"S101"):
        fail(f"{page_name}: bad MBP1 header")
    if length != len(data) or length > 0xF00000 or crc != zlib.crc32(data) or head_crc != zlib.crc32(page[:28]):
        fail(f"{page_name}: bad length or CRC32")
    kernel, klen, kcrc, rootfs, rlen, rcrc = struct.unpack_from(">6I", data, 8)
    if data[:8] != b"MBF1\0\1\0\0" or data[0x20:0x28] != b"S1010\0\0\0" or kernel != 0x10000 or rootfs != 0x1A0000:
        fail(f"{name}: bad MBF1 header")
    if struct.unpack_from(">I", data, 0x3C)[0] != zlib.crc32(data[:0x3C]) or any(data[0x30:0x3C]):
        fail(f"{name}: bad CRC32 of the MBF1 header")
    if kcrc != zlib.crc32(data[kernel : kernel + klen]) or rcrc != zlib.crc32(data[rootfs : rootfs + rlen]):
        fail(f"{name}: bad CRC32 of the kernel or the rootfs")
    if data[kernel : kernel + 16] != struct.pack(">4sIII", b"cr6b", 0x80600000, 0x30000, klen - 16) or klen > 0xA00000:
        fail(f"{name}: bad cr6b header")
    if klen < 0x190000 + rlen or data[rootfs : rootfs + 4] != b"hsqs" or struct.unpack_from("<Q", data, rootfs + 40)[0] > rlen:
        fail(f"{name}: bad rootfs")
    if data[kernel + klen :] != b"\xde\xad\xc0\xde":
        fail(f"{name}: no end marker")
    if any(struct.pack(">I", 0xA5A50000 + i) in data for i in range(1, 6)):
        fail(f"{name}: addresses in the device tree are not filled in")
    print(f"OK {name}: MBF1, {len(data)} bytes")


def check_mouseboot_v5(name, data):
    """The same checks as in mboot.c of MouseBOOT v5."""
    kernel, klen, kcrc, rootfs, rlen, rcrc = struct.unpack_from(">6I", data, 8)
    if data[:8] != b"MBF1\0\1\0\0" or data[0x20:0x28] != b"S1010\0\0\0" or any(data[0x30:0x3C]) or \
            struct.unpack_from(">I", data, 0x3C)[0] != zlib.crc32(data[:0x3C]) or len(data) > 0xF50000:
        fail(f"{name}: bad MBF1 header")
    if rootfs != 0x170000 or kernel < rootfs + rlen or kernel + klen > len(data):
        fail(f"{name}: bad place of the kernel or the rootfs")
    if kcrc != zlib.crc32(data[kernel : kernel + klen]) or rcrc != zlib.crc32(data[rootfs : rootfs + rlen]):
        fail(f"{name}: bad CRC32 of the kernel or the rootfs")
    if data[kernel : kernel + 16] != struct.pack(">4sIII", b"cr6b", 0x80600000, 0x30000, klen - 16) or klen % 2 or klen > 0xA00000:
        fail(f"{name}: bad cr6b header")
    if data[rootfs : rootfs + 4] != b"hsqs" or struct.unpack_from("<Q", data, rootfs + 40)[0] > rlen:
        fail(f"{name}: bad rootfs")
    if (kernel + klen) % 0x10000 == 0 or len(data) % 0x10000 != 4 or data[-4:] != b"\xde\xad\xc0\xde":
        fail(f"{name}: no end marker, or sysupgrade of v4 would accept it")
    if any(struct.pack(">I", 0xA5A50000 + i) in data for i in range(1, 6)):
        fail(f"{name}: addresses in the device tree are not filled in")
    print(f"OK {name}: MBF1 for v5, {len(data)} bytes")


def main():
    if len(sys.argv) != 2:
        sys.exit(f"Usage: {sys.argv[0]} <images-dir>")
    directory = Path(sys.argv[1])
    check_dlink(*one(directory, "factory-dir815ac.bin"))
    check_sercomm(*one(directory, "sysupgrade.bin"))
    check_mouseboot(*one(directory, "sysupgrade-mouseboot.bin"), *one(directory, "factory-mouseboot.mbp"))
    check_mouseboot_v5(*one(directory, "sysupgrade-mouseboot-v5.bin"))
    name, data = one(directory, "factory-beeline.img")
    if data[:7] != b"sErCoMm" or sum(data) & 0xFF:
        fail(f"{name}: bad Beeline container")
    print(f"OK {name}: sha256 {hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    main()
