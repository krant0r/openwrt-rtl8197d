#!/usr/bin/env python3
"""Number the rows of Markdown tables in the first column.

Usage: number-tables.py FILE...

Run it again after adding or moving a row. Rows whose first cell is empty
(section titles, notes) get no number. English pages (*.en.md) use "#" as the
title of the column, the others use "№".
"""
import re
import sys

SEPARATOR = re.compile(r"^\s*\|(\s*:?-+:?\s*\|)+\s*$")
NUMBERED = re.compile(r"^(\s*\|)\s*(?:№|#)\s*\|")
FIRST_CELL = re.compile(r"^\s*\|\s*([^|]*?)\s*\|")


def number(text, title):
    lines = text.split("\n")
    fenced = False
    i = 0
    while i < len(lines):
        if lines[i].lstrip().startswith("```"):
            fenced = not fenced
        if fenced or i == 0 or not SEPARATOR.match(lines[i]) or "|" not in lines[i - 1]:
            i += 1
            continue
        done = NUMBERED.match(lines[i - 1])
        end = i + 1
        while end < len(lines) and lines[end].lstrip().startswith("|"):
            end += 1
        count = 0
        for n in range(i - 1, end):
            line = lines[n]
            if done:  # drop the old number first
                line = re.sub(r"^(\s*\|)[^|]*\|", r"\1", line, count=1)
            if n == i - 1:
                cell = f" {title} |"
            elif n == i:
                cell = "---|"
            elif FIRST_CELL.match(line).group(1):
                count += 1
                cell = f" {count} |"
            else:
                cell = "  |"
            lines[n] = line.replace("|", "|" + cell, 1)
        i = end
    return "\n".join(lines)


for path in sys.argv[1:]:
    with open(path, encoding="utf-8", newline="") as f:
        old = f.read()
    new = number(old, "#" if path.endswith(".en.md") else "№")
    if new != old:
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(new)
        print("numbered", path)
