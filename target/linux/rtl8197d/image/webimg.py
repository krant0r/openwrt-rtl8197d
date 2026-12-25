# SPDX-License-Identifier: GPL-2.0-only
"""U1/U2: what the stock web upgrade accepts, as an offline checker and packer.

Read from the stock boa (sym.UpgradeByData 0x465408, called from formUpload at 0x452960 with the model string
at 0x4750cc). The file is a run of sections, each a 16-byte header (magic, start, burn address, length,
big-endian) and its payload:
  cr6c kernel   payload sums to 0 as 16-bit big-endian words (0x465270)  -> /dev/mtdblock0 at burn, header included
  w6cg web      payload sums to 0 as bytes, length <= 8 MiB (0x465300)  -> /dev/mtdblock0 at burn, header included
  r6cr rootfs   payload sums to 0 as 16-bit big-endian words            -> /dev/mtdblock1 at 0, header dropped
At most three sections (the table at 0x4922f4 is 3 x 0x30). After the last one the model string must
follow, else "Invalid firmware."; an unknown magic before any section is "Invalid file format.". There is
no signature, no hardware ID and no size check: boa hands the table to /bin/fwd. The partition limits
below come from the unit's /proc/mtd (T-1), so this checker refuses what would overrun a partition.
"""
import struct
import sys
from dataclasses import dataclass

MODEL = b"TOTOLINK-N302R-Plus-V3.0.0\n"
MTD0, MTD1 = 0x180000, 0x260000
FIX = {"cr6c": 2, "r6cr": 2, "w6cg": 1, "cs6c": 2}  # bytes appended to make the sum zero; boa refuses cs6c
LOG = 0x3f8000  # M5: the parachute's flash log, the last 32 KiB of flash; a cs6c section must end before it


class Rejected(Exception):
    pass


@dataclass
class Section:
    magic: str
    start: int
    burn: int
    payload: bytes

    @property
    def device(self):
        return "/dev/mtdblock1" if self.magic == "r6cr" else "/dev/mtdblock0"

    @property
    def flash_offset(self):
        return 0 if self.magic == "r6cr" else self.burn

    @property
    def flash_size(self):
        return len(self.payload) + (0 if self.magic == "r6cr" else 16)


def sum16(data):
    return sum(struct.unpack(f">{len(data) // 2}H", data[:len(data) // 2 * 2])) & 0xffff


def check(data, tftp=False):
    """tftp: the bootloader's AUTOBURN instead of boa, which also takes cs6c (M5's one-section image)."""
    secs, off = [], 0
    while off + 16 < len(data):
        magic = data[off:off + 4].decode("latin-1")
        if magic not in FIX or magic == "cs6c" and not tftp:
            if data[off:off + len(MODEL.rstrip())] == MODEL.rstrip():
                break
            raise Rejected("Invalid firmware." if secs else "Invalid file format.")
        start, burn, n = struct.unpack(">III", data[off + 4:off + 16])
        payload = data[off + 16:off + 16 + n]
        ok = (sum(payload) & 0xff == 0 and n <= 0x800000) if magic == "w6cg" else sum16(payload) == 0
        if not ok or len(payload) != n:
            raise Rejected(f"Image checksum mismatched. ({magic} at {off:#x})")
        secs.append(Section(magic, start, burn, payload))
        if len(secs) > 3:
            raise Rejected("more than 3 sections: boa's table holds 3")
        off += 16 + n
    else:
        raise Rejected("Invalid firmware." if secs else "No valid image.")
    if not secs:
        raise Rejected("No valid image.")
    for s in secs:
        # The bootloader's TFTP AUTOBURN writes each section at its own burn address (r6cr too, without its
        # header), so these must be right even though boa ignores r6cr's: never below 0x10000 (bootloader and
        # the hw settings at 0x6000 with the Wi-Fi calibration), r6cr exactly at mtd1's start.
        if s.burn < 0x10000 if s.magic != "r6cr" else s.burn != MTD0:
            raise Rejected(f"{s.magic} burn address {s.burn:#x}: the bootloader's TFTP route would write it there")
        limit = MTD1 if s.magic == "r6cr" else LOG if s.magic == "cs6c" else MTD0
        if s.flash_offset + s.flash_size > limit:
            raise Rejected(f"{s.magic} ends at {s.flash_offset + s.flash_size:#x}, past the end of "
                           f"{'mtd1' if s.magic == 'r6cr' else 'mtd0'} ({limit:#x})")
    return secs


def pack(sections):
    """sections: (magic, start, burn, payload) without fix bytes. Appends the fix bytes, headers and the model."""
    out = b""
    for magic, start, burn, payload in sections:
        if magic == "w6cg":
            payload += bytes([-sum(payload) & 0xff])
        else:
            payload += b"\0" * (len(payload) % 2)
            payload += struct.pack(">H", -sum16(payload) & 0xffff)
        out += magic.encode() + struct.pack(">III", start, burn, len(payload)) + payload
    return out + MODEL


def from_backup(mtd0, mtd1, rootfs_start=0x2d0000, web=True):
    """The unit's own firmware as an upgrade file (U3): the w6cg and cr6c sections exactly as they sit in mtd0, and
    mtd1 up to the first zero 16-bit sum past the squashfs as r6cr. Uploading it rewrites the bytes already there.
    web=False leaves out w6cg: the bootloader's TFTP recovery file (its AUTOBURN table has no w6cg)."""
    out = b""
    for burn in (0x10000, 0x60000)[0 if web else 1:]:
        n = struct.unpack(">I", mtd0[burn + 12:burn + 16])[0]
        out += mtd0[burn:burn + 16 + n]
    total, end = 0, (struct.unpack("<Q", mtd1[40:48])[0] + 1) // 2 * 2
    for i in range(0, len(mtd1), 2):
        total = (total + struct.unpack(">H", mtd1[i:i + 2])[0]) & 0xffff
        if i + 2 >= end and total == 0:
            break
    else:
        raise Rejected("no zero-sum end found in mtd1")
    rootfs = mtd1[:i + 2]
    return out + b"r6cr" + struct.pack(">III", rootfs_start, 0x180000, len(rootfs)) + rootfs + MODEL


KERNEL_LIMIT = 0x120000 - 0x8000  # cr6c section at 0x60000, header and fix word included, with 32 KiB to spare
STUB, ROOTFS = 0x180000, 0x181000


def v3_stub():
    """4 KiB at flash 0x180000 that the stock stage 2 (0x80407f0c) takes for a squashfs v3 rootfs: 'hsqs', then
    bytes_used (BE u32 at +8) = 0, so it sums 0x282 bytes as BE 16-bit words; the word at +0x10 makes that 0."""
    stub = bytearray(0x1000)
    stub[:4] = b"hsqs"
    stub[0x10:0x12] = struct.pack(">H", -sum16(bytes(stub[:0x282])) & 0xffff)
    return bytes(stub)


def build(kernel, entry, squashfs):
    """U4's file: our zboot kernel as cr6c at 0x60000 (loaded and entered at entry), and stub + squashfs v4 as r6cr
    at 0x180000. No w6cg: the stock web pages at 0x10000 stay for the TFTP recovery."""
    if 16 + len(kernel) + len(kernel) % 2 + 2 > KERNEL_LIMIT:
        raise Rejected(f"kernel section {16 + len(kernel) + 2:#x} B > {KERNEL_LIMIT:#x}")
    return pack([("cr6c", entry, 0x60000, kernel), ("r6cr", 0x2d0000, STUB, v3_stub() + squashfs)])


def build_cs6c(kernel, entry, squashfs):
    """M5's file for the bootloader's TFTP: one cs6c section at 0x60000, loaded and entered at entry, with the zboot
    kernel and then the squashfs v4 on the next 4 KiB step of flash (mtdsplit_cs6c finds it there). No v3 stub and no
    kernel slot: cs6c skips the bootloader's rootfs check, and nothing limits its length (docs/space-plan.md)."""
    body = kernel + b"\0" * (-(16 + len(kernel)) % 0x1000) + squashfs
    if 0x60000 + 16 + len(body) + len(body) % 2 + 2 > LOG:
        raise Rejected(f"cs6c section ends past the flash log at {LOG:#x}")
    return pack([("cs6c", entry, 0x60000, body)])


def check_cs6c(flash):
    """What the bootloader sees on M5's flash: cs6c at 0x60000, no other kernel header on its scan's 4 KiB steps (an
    armed xs6c must land in download mode) and none at 0x10000-0x30000, and a squashfs v4 on a 4 KiB step inside."""
    for off in (0x10000, 0x20000, 0x30000, *range(0x61000, STUB, 0x1000)):
        if flash[off:off + 4] in (b"cr6c", b"cs6c"):
            raise Rejected(f"kernel header at {off:#x}: an armed parachute would boot it instead of download mode")
    if flash[0x60000:0x60004] != b"cs6c":
        raise Rejected("no cs6c at 0x60000")
    end = 0x60010 + struct.unpack(">I", flash[0x6000c:0x60010])[0]
    sq = next((o for o in range(0x61000, end, 0x1000) if flash[o:o + 4] == b"hsqs"), None)
    if sq is None or struct.unpack("<H", flash[sq + 28:sq + 30])[0] != 4 or sq + struct.unpack("<Q", flash[sq + 40:sq + 48])[0] > end:
        raise Rejected("no squashfs v4 inside the cs6c section")
    return sq, end


def compose(secs, mtd0, mtd1):
    """The flash (mtd0 + mtd1) after /bin/fwd wrote these sections over it."""
    mtd = {"/dev/mtdblock0": bytearray(mtd0), "/dev/mtdblock1": bytearray(mtd1)}
    for dev, off, data in writes(secs):
        mtd[dev][off:off + len(data)] = data
    return bytes(mtd["/dev/mtdblock0"] + mtd["/dev/mtdblock1"])


def check_layout(flash):
    """What the stock bootloader will see on our flash. Its rootfs scan tries 0xe0000, 0xf0000 and 0x130000 before
    0x180000, so none may hold a squashfs magic; the parachute's xr6c at 0x60000 leads to download mode only if no
    other 4 KiB step up to 0x180000 holds a kernel header (check_image's scan)."""
    sq = (b"hsqs", b"sqsh")
    for off in (0xe0000, 0xf0000, 0x130000):
        if flash[off:off + 4] in sq:
            raise Rejected(f"squashfs magic at {off:#x}: the bootloader's rootfs scan would stop there")
    for off in range(0x61000, STUB, 0x1000):
        if flash[off:off + 4] in (b"cr6c", b"cs6c"):
            raise Rejected(f"kernel header at {off:#x}: an armed parachute would boot it instead of download mode")
    n = struct.unpack(">I", flash[STUB + 8:STUB + 12])[0] + 0x282
    if flash[STUB:STUB + 4] not in sq or sum16(flash[STUB:STUB + n]) != 0:
        raise Rejected(f"v3 stub at {STUB:#x}: no squashfs magic or a 16-bit sum over {n:#x} B that isn't 0")
    if flash[ROOTFS:ROOTFS + 4] != b"hsqs" or struct.unpack("<H", flash[ROOTFS + 28:ROOTFS + 30])[0] != 4:
        raise Rejected(f"no squashfs v4 at {ROOTFS:#x}")


def writes(secs):
    """(device, offset, bytes) that /bin/fwd would write for these sections."""
    return [(s.device, s.flash_offset, s.payload if s.magic == "r6cr" else
             s.magic.encode() + struct.pack(">III", s.start, s.burn, len(s.payload)) + s.payload) for s in secs]


if __name__ == "__main__":
    if sys.argv[1] == "--build-cs6c":  # --build-cs6c vmlinuz.bin ENTRY rootfs.squashfs OUT [mtd0 mtd1 mtd2]
        img = build_cs6c(open(sys.argv[2], "rb").read(), int(sys.argv[3], 16), open(sys.argv[4], "rb").read())
        open(sys.argv[5], "wb").write(img)
        sys.argv[1:] = sys.argv[5:]
    if not sys.argv[1].startswith("--") and open(sys.argv[1], "rb").read(4) == b"cs6c":  # IMAGE [mtd0 mtd1 mtd2]
        img = open(sys.argv[1], "rb").read()
        s = check(img, tftp=True)[0]
        print(f"cs6c start={s.start:#x} -> flash {s.burn:#x}-{s.burn + s.flash_size:#x}, {LOG - s.burn - s.flash_size} B "
              f"free before the flash log at {LOG:#x}; TFTP only (boa refuses cs6c)")
        if len(sys.argv) > 4:
            flash = bytearray(b"".join(open(f, "rb").read() for f in sys.argv[2:5]))
            flash[s.burn:s.burn + s.flash_size] = writes([s])[0][2]
            sq, end = check_cs6c(flash)
            print(f"bootloader layout OK: squashfs v4 at {sq:#x}, section ends {end:#x}, no stray cr6c/cs6c")
        sys.exit(0)
    if sys.argv[1] == "--build":  # --build vmlinuz.bin ENTRY rootfs.squashfs OUT [mtd0 mtd1]
        open(sys.argv[5], "wb").write(build(open(sys.argv[2], "rb").read(), int(sys.argv[3], 16),
                                            open(sys.argv[4], "rb").read()))
        sys.argv[1:] = sys.argv[5:]
    elif sys.argv[1] in ("--from-backup", "--recovery-from-backup"):
        open(sys.argv[4], "wb").write(from_backup(open(sys.argv[2], "rb").read(), open(sys.argv[3], "rb").read(),
                                                  web=sys.argv[1] == "--from-backup"))
        sys.argv[1:] = [sys.argv[4], sys.argv[2], sys.argv[3]]
    for s in check(open(sys.argv[1], "rb").read()):
        print(f"{s.magic} start={s.start:#x} -> {s.device} @ {s.flash_offset:#x}, {s.flash_size:#x} bytes")
    print("passes the stock web upgrade's checks")
    if len(sys.argv) > 2:
        mtd = {f"/dev/mtdblock{n}": open(f, "rb").read() for n, f in enumerate(sys.argv[2:4])}
        for dev, off, data in writes(check(open(sys.argv[1], "rb").read())):
            same = mtd[dev][off:off + len(data)] == data
            print(f"{dev} @ {off:#x}, {len(data):#x} bytes: {'identical to' if same else 'DIFFERS from'} the backup")
        secs = check(open(sys.argv[1], "rb").read())
        if secs[-1].magic == "r6cr" and secs[-1].payload[:0x1000] == v3_stub():
            check_layout(compose(secs, mtd["/dev/mtdblock0"], mtd["/dev/mtdblock1"]))
            k = next(s for s in secs if s.magic == "cr6c")
            if k.flash_size > KERNEL_LIMIT:
                raise Rejected(f"kernel section {k.flash_size:#x} B > {KERNEL_LIMIT:#x}")
            print(f"bootloader layout OK: cr6c {k.flash_size:#x} B <= {KERNEL_LIMIT:#x} (spare {KERNEL_LIMIT - k.flash_size} B), "
                  f"v3 stub sum 0 at {STUB:#x}, squashfs v4 at {ROOTFS:#x}, no stray hsqs/sqsh or cr6c/cs6c")
