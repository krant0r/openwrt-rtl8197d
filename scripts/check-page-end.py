#!/usr/bin/env python3
"""Check a kernel for jumps that the Lexra RLX5281 can execute wrongly.

A jump from the last 64 bytes of one page to the last two words of another page
can skip the words left in the target page. Direct jumps like that are an error,
and so is a return from an exception at the end of a page: it can go anywhere.
Returns are only reported: they depend on where a call happens to be placed.
Jump tables are only reported too: the match of table and jump is a guess.

Usage: check-page-end.py vmlinux [module.ko ...]
"""
import bisect
import collections
import struct
import sys

STT_FUNC = 2
JR_RA = 0x03E00008
JR_K0_K1 = (0x03400008, 0x03600008)
# Written at boot, so the code in the file says nothing about them
GENERATED = {"tlbmiss_handler_setup_pgd", "handle_tlbm", "handle_tlbs",
             "handle_tlbl", "clear_page", "copy_page"}


def sections(data):
    if data[:6] != b"\x7fELF\x01\x02":
        raise ValueError("not a 32-bit big-endian ELF")
    shoff, = struct.unpack_from(">I", data, 32)
    size, count = struct.unpack_from(">HH", data, 46)
    return [struct.unpack_from(">10I", data, shoff + i * size) for i in range(count)]


def functions(data, secs):
    """Yield (value, name, section index) of every function symbol."""
    for sec in secs:
        if sec[1] != 2:
            continue
        strtab = secs[sec[6]][4]
        for off in range(sec[4], sec[4] + sec[5], 16):
            name, value, _, info, _, index = struct.unpack_from(">IIIBBH", data, off)
            if info & 15 == STT_FUNC and 0 < index < 0xFF00:
                start = strtab + name
                yield value, data[start:data.index(b"\0", start)].decode(), index


def risky_source(addr):
    return addr & 0xFFF >= 0xFC0


def risky_target(addr):
    return addr & 0xFFF >= 0xFF8


def check_kernel(path):
    with open(path, "rb") as f:
        data = f.read()
    secs = sections(data)
    names = {}
    for value, name, _ in functions(data, secs):
        names.setdefault(value, name)
    if not names:
        raise ValueError(f"{path}: no function symbols")
    starts = sorted(names)

    def owner(addr):
        return starts[max(bisect.bisect_right(starts, addr) - 1, 0)]

    def label(addr):
        return f"{names[owner(addr)]}+{addr - owner(addr):#x}"

    returns = collections.defaultdict(list)
    tails = collections.defaultdict(set)
    calls, direct, exits, indirect = [], [], [], []
    for sec in secs:
        if sec[1] != 1 or not sec[2] & 4:  # PROGBITS, executable
            continue
        words = struct.unpack_from(f">{sec[5] // 4}I", data, sec[4])
        for i, word in enumerate(words):
            addr = sec[3] + 4 * i
            op = word >> 26
            if word == JR_RA:
                returns[owner(addr)].append(addr)
                continue
            if word & 0xFC1FFFFF == 8:  # jr
                if risky_source(addr):
                    if word not in JR_K0_K1:
                        indirect.append(addr)
                    elif not names[owner(addr)].startswith("except_vec"):
                        exits.append(addr)  # vectors are copied elsewhere
                continue
            if op in (2, 3):
                target = (addr & 0xF0000000) | (word & 0x3FFFFFF) << 2
                if op == 2 and target in names:
                    tails[owner(addr)].add(target)
                if op == 3 and risky_target(addr + 8):
                    calls.append((addr, target))
            elif op in (4, 5, 6, 7) or (op == 1 and word >> 16 & 31 in (0, 1, 16, 17)):
                target = addr + 4 + 4 * ((word & 0xFFFF ^ 0x8000) - 0x8000)
            else:
                continue
            if risky_source(addr) and risky_target(target) and addr >> 12 != target >> 12:
                direct.append((addr, target))

    for addr, target in direct:
        print(f"ERROR: {addr:08x} {label(addr)} jumps to {target:08x} {label(target)}")

    for addr in exits:
        print(f"ERROR: {addr:08x} {label(addr)} leaves an exception at a page end")
    misplaced = [a for a in starts if names[a] in GENERATED and a & 511]
    for addr in misplaced:
        print(f"ERROR: {names[addr]} at {addr:08x} is not aligned to 512 bytes")

    tables = collections.defaultdict(set)
    if indirect:
        for sec in secs:
            if sec[1] != 1 or sec[2] & 6 != 2:  # PROGBITS, allocated, not code
                continue
            for word in struct.unpack_from(f">{sec[5] // 4}I", data, sec[4]):
                if risky_target(word) and word & 3 == 0 and word >= starts[0]:
                    tables[owner(word)].add(word)
    for addr in indirect:
        for target in tables[owner(addr)]:
            if addr >> 12 != target >> 12:
                print(f"note: {addr:08x} {label(addr)} may jump to {target:08x}")

    for addr, target in calls:
        seen, queue = set(), [target]
        while queue:
            func = queue.pop()
            if func in seen:
                continue
            seen.add(func)
            queue.extend(tails[func])
            for ret in returns[func]:
                if risky_source(ret) and ret >> 12 != addr + 8 >> 12:
                    print(f"note: {label(ret)} returns to {addr + 8:08x} {label(addr + 8)}")

    odd = [a for a in starts if a & 15]
    at_end = [a for a in starts if risky_target(a)]
    for addr in at_end:
        print(f"note: {names[addr]} starts at {addr:08x}")
    print(f"{path}: {len(starts)} functions, {len(odd)} not aligned to 16 bytes, "
          f"{len(at_end)} at a page end, {len(direct)} dangerous direct jumps")
    # Labels inside assembly functions may be unaligned; compiled code may not
    return bool(direct or exits or misplaced) or len(odd) > len(starts) // 50


def check_modules(paths):
    total = odd = 0
    for path in paths:
        with open(path, "rb") as f:
            data = f.read()
        secs = sections(data)
        for value, name, index in functions(data, secs):
            total += 1
            if value & 15 or secs[index][8] < 16:
                odd += 1
                if odd <= 20:
                    print(f"note: {path}: {name} is not aligned to 16 bytes")
    if total:
        print(f"modules: {total} functions, {odd} not aligned to 16 bytes")
    return odd > total // 50


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    bad = check_kernel(sys.argv[1])
    bad = check_modules(sys.argv[2:]) or bad
    sys.exit(1 if bad else 0)
