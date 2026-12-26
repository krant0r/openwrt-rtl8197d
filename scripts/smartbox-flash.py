#!/usr/bin/env python3
"""Calibration, MAC partition and full flash images for the Beeline Smart Box One.

  smartbox-flash.py show  <dump>                      print MAC and calibration
  smartbox-flash.py cal   <dump> <out> [changes]      write h601-cal.bin
  smartbox-flash.py mac   <dump> <out> [changes]      write the "MAC" partition (D-Link layout)
  smartbox-flash.py full-dlink <boot> <dump> <dlink_sysupgrade.bin> <out> [changes]
  smartbox-flash.py full-sercomm <dump> <sercomm_sysupgrade.bin> <out>

<dump>  a backup of THE SAME router: the whole flash (16 MiB), only its first
        128 KiB (mtd0) on the Sercomm bootloader, or an h601-cal.bin file
<boot>  a whole-flash dump of a router with the D-Link bootloader, or the
        conversion file that starts with "boot"

changes, all optional, also from smartbox.conf next to this script:
  --mac 00:11:22:33:44:55   LAN address, not for "cal"
  --power-2g A,B            power index of antennas A and B, all channels
  --power-5g A,B            20-63, one step is 0.5 dB
  --xtal-2g N  --xtal-5g N  crystal trim, 1-62

full-*  gives exactly 16 MiB for a programmer. Do not feed it to a web page.
Nothing here writes to a router. The results belong to one router: they hold
its addresses. Do not publish them.
"""
import argparse
import hashlib
import os
import re
import struct
import sys
import zlib

FLASH = 0x1000000
CAL_LEN = 0xC94
WLAN, WLAN_LEN = 6 + 13, 0x640
CCK, HT40, XTAL, HT40_5G = 0x30, 0x4C, 0x95, 0xA3
FOREIGN = bytes.fromhex("1c5f2be4a628")	# in every converted router
SER_FW, SER_END = 0x3D0000, 0xF90000
DL_MAC, DL_FW = 0x10000, 0x30000


def die(msg):
    sys.exit(f"error: {msg}")


def read(name):
    with open(name, "rb") as f:
        return f.read()


def write(name, data):
    try:
        f = open(name, "xb")
    except FileExistsError:
        die(f"{name} exists, not overwriting it")
    with f:
        f.write(data)
    print(f"{name}: {len(data)} bytes, sha256 {hashlib.sha256(data).hexdigest()}")


def cal_ok(cal):
    return (len(cal) == CAL_LEN and cal[:4] == b"H601" and
            struct.unpack_from(">H", cal, 4)[0] == CAL_LEN - 6 and
            sum(cal[6:]) & 0xFF == 0)


def find_cal(dump):
    for off in (0x16000, 0x11000, 0x1000, 0):
        cal = dump[off:off + CAL_LEN]
        if cal_ok(cal):
            return bytearray(cal)
    die("no valid H601 block in the dump")


def mac_ok(mac):
    return len(mac) == 6 and not mac[0] & 1 and any(mac[2:]) and mac != FOREIGN


def find_mac(dump):
    if len(dump) >= 0x20000 and mac_ok(dump[0x1E000:0x1E006]) and dump[0x1FFBA:0x1FFC1] == b"sErCoMm":
        return dump[0x1E000:0x1E006]
    for off in (0x10000, 0):
        m = re.match(rb"(?:[0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}", dump[off:off + 17])
        if m and mac_ok(bytes.fromhex(m[0].decode().replace(":", ""))):
            return bytes.fromhex(m[0].decode().replace(":", ""))
    return None


def pair(text):
    vals = [int(v) for v in text.split(",")]
    if len(vals) == 1:
        vals *= 2
    if len(vals) != 2 or not all(20 <= v <= 63 for v in vals):
        raise argparse.ArgumentTypeError("one or two numbers from 20 to 63")
    return vals


def trim(text):
    if not 1 <= int(text) <= 62:
        raise argparse.ArgumentTypeError("a number from 1 to 62")
    return int(text)


def change(cal, args):
    base5 = WLAN + WLAN_LEN
    for path in range(2):
        if args.power_2g:
            for field in (CCK, HT40):
                p = WLAN + field + 14 * path
                cal[p:p + 14] = bytes([args.power_2g[path]]) * 14
        if args.power_5g:
            p = base5 + HT40_5G + 196 * path
            cal[p:p + 196] = bytes([args.power_5g[path]]) * 196
    if args.xtal_2g:
        cal[WLAN + XTAL] = args.xtal_2g
    if args.xtal_5g:
        cal[base5 + XTAL] = args.xtal_5g
    cal[-1] = (cal[-1] - sum(cal[6:])) & 0xFF
    assert cal_ok(cal)
    return cal


def config():
    name = os.path.join(os.path.dirname(os.path.abspath(__file__)), "smartbox.conf")
    if not os.path.exists(name):
        return []
    print("using", name)
    opts = []
    with open(name, encoding="utf-8") as f:
        for line in f:
            line = line.split("#")[0].strip()
            if not line:
                continue
            key, sep, val = (s.strip() for s in line.partition("="))
            if not sep or not val or key not in ("mac", "power_2g", "power_5g", "xtal_2g", "xtal_5g"):
                die(f"{name}: cannot read '{line}'")
            opts += ["--" + key.replace("_", "-"), val]
    return opts


def own_mac(dump, args):
    try:
        mac = bytes.fromhex(args.mac.replace(":", "")) if args.mac else find_mac(dump)
    except ValueError:
        mac = None
    if not mac or not mac_ok(mac):
        die("no usable MAC, give one with --mac or in smartbox.conf")
    return mac


def show(dump):
    mac = find_mac(dump)
    print("MAC   ", mac.hex(":") if mac else "none of its own")
    cal = find_cal(dump)
    for path, name in enumerate("AB"):
        for field, title in ((CCK, "CCK "), (HT40, "HT40")):
            p = WLAN + field + 14 * path
            print(f"2.4 GHz {title} antenna {name}, channels 1-14:", *cal[p:p + 14])
    for path, name in enumerate("AB"):
        p = WLAN + WLAN_LEN + HT40_5G + 196 * path - 1
        print(f"5 GHz antenna {name}:", *(f"{c}={cal[p + c]}" for c in (36, 44, 52, 60, 100, 116, 132, 149, 157, 165)))
    print("crystal trim 2.4 GHz:", cal[WLAN + XTAL], " 5 GHz:", cal[WLAN + WLAN_LEN + XTAL])


def mac_partition(mac, cal):
    part = bytearray(b"\xff" * 0x10000)
    text = mac.hex(":").encode() + b"\0"
    part[:len(text)] = text
    part[0x1000:0x1000 + CAL_LEN] = cal
    return bytes(part)


def sum16(data):
    return sum(struct.unpack(f">{len(data) // 2}H", data)) & 0xFFFF


def full_dlink(boot, mac, cal, image):
    if boot[:4] == b"boot":
        boot = boot[16:]
    if boot[DL_FW:DL_FW + 4] != b"cr6b":
        die("<boot> does not have the D-Link layout")
    if image[:4] != b"cr6b":
        die("not an image for the D-Link bootloader")
    size = struct.unpack_from(">I", image, 12)[0]
    if sum16(image[16:16 + size]):
        die("the kernel in the image is damaged")
    if len(image) > FLASH - DL_FW:
        die("the image does not fit")
    flash = bytearray(b"\xff" * FLASH)
    flash[:DL_FW] = boot[:DL_FW]
    flash[DL_MAC:DL_MAC + 0x10000] = mac_partition(mac, cal)
    flash[DL_FW:DL_FW + len(image)] = image
    return bytes(flash)


def full_sercomm(dump, image):
    if len(dump) != FLASH or dump[0x1FFBA:0x1FFC1] != b"sErCoMm":
        die("needs a whole-flash dump with the Sercomm bootloader")
    find_cal(dump)
    if image[:4] != b"Ser\0" or len(image) > SER_END - SER_FW:
        die("not an image for the Sercomm bootloader")
    flash = bytearray(dump)
    flash[SER_FW:SER_END] = image.ljust(SER_END - SER_FW, b"\xff")
    count = struct.unpack_from("<I", flash, SER_FW + 12)[0]
    if not 1 <= count <= 8:
        die("the image is damaged")
    for i in range(count):
        addr, size, crc = struct.unpack_from("<III", flash, SER_FW + 0x10 + 0x18 * i)
        if zlib.crc32(flash[addr:addr + size]) != crc:
            die("the image is damaged")
    return bytes(flash)


def main():
    par = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = par.add_subparsers(dest="cmd", required=True)
    for cmd, names in (("show", "dump"), ("cal", "dump out"), ("mac", "dump out"),
                       ("full-dlink", "boot dump image out"), ("full-sercomm", "dump image out")):
        p = sub.add_parser(cmd)
        for name in names.split():
            p.add_argument(name)
        if cmd in ("cal", "mac", "full-dlink"):
            p.add_argument("--mac")
            p.add_argument("--power-2g", type=pair)
            p.add_argument("--power-5g", type=pair)
            p.add_argument("--xtal-2g", type=trim)
            p.add_argument("--xtal-5g", type=trim)
    argv = sys.argv[1:]
    if argv and argv[0] in ("cal", "mac", "full-dlink"):
        argv[1:1] = config()
    args = par.parse_args(argv)

    dump = read(args.dump)
    if args.cmd == "show":
        show(dump)
    elif args.cmd == "cal":
        write(args.out, bytes(change(find_cal(dump), args)))
    elif args.cmd == "mac":
        write(args.out, mac_partition(own_mac(dump, args), change(find_cal(dump), args)))
    elif args.cmd == "full-dlink":
        write(args.out, full_dlink(read(args.boot), own_mac(dump, args),
                                   change(find_cal(dump), args), read(args.image)))
    else:
        write(args.out, full_sercomm(dump, read(args.image)))


if __name__ == "__main__":
    main()
