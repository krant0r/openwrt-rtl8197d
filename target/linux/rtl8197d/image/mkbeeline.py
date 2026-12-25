#!/usr/bin/env python3
"""Build a Stock Beeline Smart Box One (Sercomm S1010, HWID BMH) web-UI factory image.

Verified against stock Beeline 2.0.22 /usr/sbin/image_ctrl:
  - Bytes 0..511: 512-byte Sercomm header:
      0x000..0x006: b"sErCoMm"
      0x007..0x03e: 56-byte binary PID matching /dev/mtd0 @ 0x1ffc1..0x1fff8
                    (HWVER=0001, HWID=BMH, flags=0x00000003, SWVER=2099)
      0x03f..0x045: b"sErCoMm"
      0x046..0x1fe: 0x00 padding
      0x1ff       : 1-byte checksum so 8-bit sum of entire file == 0 (mod 256)
  - Bytes 512..EOF: Standard ZIP (PK\x03\x04, method 8 = DEFLATE) containing a
    linear flash image starting at 0x000000:
      0x000000..0x3cffff: 0x00 padding (skipped by image_ctrl in normal upgrade)
      0x3d0000..end     : sercomm-mtd4.bin (Ser\0 + eRcOmM + cs6c + hsqs + 0xdeadc0de),
                          written across /dev/mtd4 (0x3d0000..0x570000) and
                          /dev/mtd5 (0x570000..0xf90000).
"""
import hashlib
import io
import struct
import sys
import zipfile

MTD4_BASE = 0x003D0000
MTD4_SIZE = 0x00BC0000
MAX_FILE_SIZE = 0x01000000

STOCK_PID_70 = bytes.fromhex(
    "734572436f4d6d00010000424d48000200004000000000000000000000000000"
    "0000000000000000000000000000030000800000000003000020990000000873"
    "4572436f4d6d"
)
assert len(STOCK_PID_70) == 70


def main():
    if len(sys.argv) != 3:
        sys.exit(f"Usage: {sys.argv[0]} <sercomm-mtd4.bin> <out-factory-beeline.img>")

    mtd4_img = open(sys.argv[1], "rb").read()
    out_path = sys.argv[2]

    if mtd4_img[:4] != b"Ser\x00":
        sys.exit(f"ERROR: input must start with Ser\\0 header (got {mtd4_img[:4]!r})")
    if len(mtd4_img) > MTD4_SIZE:
        sys.exit(f"ERROR: input too large ({len(mtd4_img)} > {MTD4_SIZE})")

    linear = (b"\x00" * MTD4_BASE) + mtd4_img

    zbuf = io.BytesIO()
    with zipfile.ZipFile(zbuf, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.writestr("S1010_openwrt.bin", linear)
    zip_bytes = zbuf.getvalue()

    assert zip_bytes[:4] == b"PK\x03\x04"
    method = struct.unpack_from("<H", zip_bytes, 8)[0]
    assert method == 8, f"Expected DEFLATE method 8, got {method}"

    hdr = bytearray(512)
    hdr[0:70] = STOCK_PID_70

    total_len = len(hdr) + len(zip_bytes)
    if total_len > MAX_FILE_SIZE:
        sys.exit(f"ERROR: output image {total_len} B > 16 MiB limit ({MAX_FILE_SIZE} B)")

    byte_sum = (sum(hdr) + sum(zip_bytes)) & 0xFF
    hdr[511] = (-byte_sum) & 0xFF

    out = bytes(hdr) + zip_bytes
    assert (sum(out) & 0xFF) == 0, "8-bit checksum failed!"

    open(out_path, "wb").write(out)
    sha = hashlib.sha256(out).hexdigest()
    print(
        f"mkbeeline: {out_path}\n"
        f"  total={len(out)} B ({len(out)/1048576:.2f} MiB), zip={len(zip_bytes)} B, mtd4={len(mtd4_img)} B\n"
        f"  8-bit sum={sum(out) & 0xFF} (OK), zip_sig={out[512:516]!r}, method={method}\n"
        f"  sha256={sha}"
    )


if __name__ == "__main__":
    main()
