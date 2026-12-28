#!/usr/bin/env python3
"""Check that every function of the I-MEM list got into the I-MEM window.

The linker ignores a name that the kernel does not have. A renamed function
(foo.isra.0, foo.constprop.0) or one that is inlined everywhere would leave
the on-chip memory without a word and only make the router slower.

Usage: check-imem.py vmlinux imem-rtl8197d.lds.h [kernel config]
The kernel config is .config next to vmlinux by default.

       check-imem.py --modules vmlinux module.lds.h module.ko ...
The same for the functions of modules. This part only warns: a function that is
not there runs from RAM. The modules must still have their symbols.
"""
import os
import re
import struct
import sys

WINDOW = 0x4000
# A branch inside a longer function could reach the end of another page
LONGEST = 0x1000 - 0x40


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


def module_functions(path):
    """Return the size of .text.imem and its {name: longest size}."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:6] != b"\x7fELF\x01\x02":
        raise ValueError(f"{path}: not a 32-bit big-endian ELF")
    shoff, = struct.unpack_from(">I", data, 32)
    size, count, shstr = struct.unpack_from(">HHH", data, 46)
    secs = [struct.unpack_from(">10I", data, shoff + i * size) for i in range(count)]

    def text(table, offset):
        start = secs[table][4] + offset
        return data[start:data.index(b"\0", start)].decode()

    imem = [i for i, sec in enumerate(secs) if text(shstr, sec[0]) == ".text.imem"]
    if not imem:
        return 0, {}
    found = {}
    for sec in secs:
        if sec[1] != 2:  # SYMTAB
            continue
        for off in range(sec[4], sec[4] + sec[5], 16):
            name, value, length, info, _, index = struct.unpack_from(">IIIBBH", data, off)
            if index == imem[0] and info & 15 == 2:
                if value % 16:
                    print(f"::warning::{text(sec[6], name)} in {path} is not aligned to 16 bytes")
                base = text(sec[6], name).split(".")[0]
                found[base] = max(length, found.get(base, 0))
    return secs[imem[0]][5], found


def check_modules(vmlinux, listing, paths):
    marks = {name: value for value, name, _ in symbols(vmlinux) if name in ("__iram", "__iram_mod_start")}
    if len(marks) != 2:
        print("I-MEM has no room for modules in this kernel")
        return
    room = marks["__iram"] + WINDOW - marks["__iram_mod_start"]
    names = {}
    with open(listing, encoding="utf-8") as f:
        for match in re.finditer(r"^\s*\*(\w+)\.o\((.*)\)", f.read(), re.M):
            names.setdefault(match[1], []).extend(re.findall(r"\.text\.(\w+)(?=\s|$)", match[2]))
    total = 0
    for module, functions in names.items():
        # The same module can also lie around without its symbols
        copies = [module_functions(path) for path in paths
                  if os.path.basename(path).replace("-", "_") == module + ".ko"]
        if not copies:
            print(f"I-MEM: {module} is not in this build")
            continue
        size, found = max(copies, key=lambda copy: (len(copy[1]), copy[0]))
        if not size:
            print(f"::warning::{module} has no code for the I-MEM")
            continue
        total += (size + 31) & ~31
        lost = [name for name in functions if name not in found]
        print(f"I-MEM: {module}: {len(functions) - len(lost)} of {len(functions)} functions, {size} bytes"
              + (f", not there: {', '.join(lost)}" if lost else ""))
        for name, length in found.items():
            if length >= LONGEST:
                print(f"::warning::{name} of {module} is too long for the I-MEM: {length} bytes")
    print(f"I-MEM: modules need {total} of the {room} bytes that the kernel leaves")
    if total > room:
        print("::warning::The I-MEM has no room for all modules, the last ones stay in RAM")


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
    if len(sys.argv) > 4 and sys.argv[1] == "--modules":
        check_modules(sys.argv[2], sys.argv[3], sys.argv[4:])
        sys.exit(0)
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    sys.exit(main(*sys.argv[1:]))
