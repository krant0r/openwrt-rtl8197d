#!/usr/bin/env python3
"""Check that every function of the I-MEM list got into the I-MEM window.

The linker ignores a name that the kernel does not have. A renamed function
(foo.isra.0, foo.constprop.0) or one that is inlined everywhere would leave
the on-chip memory without a word and only make the router slower.

Usage: check-imem.py vmlinux imem-rtl8197d.lds.h [kernel config]
The kernel config is .config next to vmlinux by default.
"""
import os
import re
import struct
import sys

WINDOW = 0x4000


def symbols(path):
    """Return a list of (value, name, is function)."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:6] != b"\x7fELF\x01\x02":
        raise ValueError(f"{path}: not a 32-bit big-endian ELF")
    shoff, = struct.unpack_from(">I", data, 32)
    size, count = struct.unpack_from(">HH", data, 46)
    secs = [struct.unpack_from(">10I", data, shoff + i * size) for i in range(count)]
    found = []
    for sec in secs:
        if sec[1] != 2:  # SYMTAB
            continue
        strtab = secs[sec[6]][4]
        for off in range(sec[4], sec[4] + sec[5], 16):
            name, value, _, info, _, index = struct.unpack_from(">IIIBBH", data, off)
            if index:
                start = strtab + name
                found.append((value, data[start:data.index(b"\0", start)].decode(), info & 15 == 2))
    return found


def wanted(path, config):
    """Function names of the list, with its #ifdef CONFIG_ blocks applied."""
    names, active = [], [True]
    with open(path, encoding="utf-8") as f:
        for line in f:
            if match := re.match(r"#ifdef (CONFIG_\w+)", line):
                active.append(active[-1] and match[1] in config)
            elif line.startswith("#endif"):
                active.pop()
            elif line.startswith("#"):
                raise ValueError(f"{path}: not supported here: {line.strip()}")
            elif active[-1] and (match := re.match(r"\*\(\.text\.(\w+)", line)):
                names.append(match[1])
    return names


def main(vmlinux, listing, config=None):
    config = config or os.path.join(os.path.dirname(vmlinux), ".config")
    with open(config, encoding="utf-8") as f:
        enabled = {line.split("=")[0] for line in f if line.rstrip().endswith("=y")}
    if "CONFIG_RTL8197D_IMEM" not in enabled:
        print("I-MEM is not used by this kernel")
        return 0
    syms = symbols(vmlinux)
    marks = {name: value for value, name, _ in syms if name in ("__iram", "__iram_tail")}
    start, end = marks["__iram"], marks["__iram_tail"]
    places = {}
    for value, name, function in syms:
        if function:
            places.setdefault(name.split(".")[0], []).append((value, name))

    names = wanted(listing, enabled)
    missing = 0
    for name in names:
        found = places.get(name, [])
        if any(start <= value < end for value, _ in found):
            continue
        missing += 1
        where = ", ".join(f"{full} at {value:08x}" for value, full in found)
        print(f"::warning::{name} is not in the I-MEM: {where or 'no such function in the kernel'}")
    print(f"I-MEM: {len(names) - missing} of {len(names)} functions, "
          f"{end - start} of {WINDOW} bytes used at {start:08x}")
    # A few lost names only cost speed, many mean that the list does not fit this kernel
    return 1 if missing * 5 > len(names) or not names or end - start > WINDOW else 0


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
