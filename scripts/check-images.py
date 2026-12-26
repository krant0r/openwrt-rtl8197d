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


def main():
    if len(sys.argv) != 2:
        sys.exit(f"Usage: {sys.argv[0]} <images-dir>")
    directory = Path(sys.argv[1])
    check_dlink(*one(directory, "factory-dir815ac.bin"))
    check_sercomm(*one(directory, "sysupgrade.bin"))
    name, data = one(directory, "factory-beeline.img")
    if data[:7] != b"sErCoMm" or sum(data) & 0xFF:
        fail(f"{name}: bad Beeline container")
    print(f"OK {name}: sha256 {hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    main()
