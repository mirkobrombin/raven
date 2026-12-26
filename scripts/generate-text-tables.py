#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mirko Brombin
# See LICENSES/MIT.txt.
"""Writes native/nt/text_tables.inc: the other case, the classes and the best fits of every UTF-16 unit as Windows tells them.

The input is what testdata/native_loader/text_tables_client.c prints on Windows when it is built with SHOW_LINES.
"""

import re
import sys


def sections(text):
    parts = re.split(r"(?m)^(case \w+ count \d+|type \d ok \d|page \d+|best \d+)\r?\n", text)
    return dict(zip(parts[1::2], parts[2::2]))


def case_runs(text):
    """Runs of units one or two apart that are all changed by the same amount."""
    cased = {int(unit, 16): int(other, 16) for unit, other in re.findall(r"(\w+)>(\w+) ", text)}
    units = sorted(cased)
    runs = []
    at = 0
    while at < len(units):
        change = cased[units[at]] - units[at]
        longest = (at, 1)
        for step in (1, 2):
            end = at
            while end + 1 < len(units) and units[end + 1] == units[end] + step and cased[units[end + 1]] - units[end + 1] == change:
                end += 1
            if end > longest[0]:
                longest = (end, step)
        runs.append((units[at], units[longest[0]], longest[1], change & 0xffff))
        at = longest[0] + 1
    return runs


def fit_runs(text):
    """Runs of units that follow each other and fit bytes that do too, or all the same one."""
    runs = []
    for unit, value in sorted((int(unit, 16), int(value, 16)) for unit, value in re.findall(r"(\w+)>(\w+) ", text)):
        if runs:
            first, count, start, step = runs[-1]
            if unit == first + count and (value == start + count * step or count == 1 and value == start):
                runs[-1] = (first, count + 1, start, step if value == start + count * step else 0)
                continue
        runs.append((unit, 1, value, 1))
    return runs


def rows(entries, per_line=8):
    for at in range(0, len(entries), per_line):
        yield "\t" + " ".join("{" + ", ".join(f"{value:#x}" for value in entry) + "}," for entry in entries[at:at + per_line])


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: generate-text-tables.py PRINTED OUTPUT")
    with open(sys.argv[1], encoding="ascii") as printed:
        found = sections(printed.read())
    lines = ["// Written by scripts/generate-text-tables.py. The first and the last unit of a run, how far apart its units are and what is added to each."]
    plain = {}
    for name, flags in (("upper", "200"), ("lower", "100")):
        plain[name] = case_runs(found[f"case {flags} count 65536"])
        lines += [f"static constexpr CaseRun {name}_runs[]{{", *rows(plain[name]), "};"]
    lines.append("// What linguistic casing changes besides.")
    for name, flags in (("upper", "1000200"), ("lower", "1000100")):
        pairs = {(int(unit, 16), int(other, 16)) for unit, other in re.findall(r"(\w+)>(\w+) ", found[f"case {flags} count 65536"])}
        pairs -= {(int(unit, 16), int(other, 16)) for unit, other in re.findall(r"(\w+)>(\w+) ", found[f"case {flags[-3:]} count 65536"])}
        lines += [f"static constexpr std::array<char16_t, 2> linguistic_{name}[]{{", *rows(sorted(pairs)), "};"]
    lines.append("// The first unit of each run and the class of all of it, up to the next run.")
    for kind in (1, 2, 4):
        runs = [(int(first, 16), int(value, 16)) for first, _, value in re.findall(r"(\w+)-(\w+):(\w+) ", found[f"type {kind} ok 1"])]
        lines += [f"static constexpr std::array<uint16_t, 2> class_{kind}_runs[]{{", *rows(runs, 12), "};"]
    lines.append("// By code page: the characters it lacks and the bytes it writes them with. The first unit, how many follow, the first's bytes and what each adds.")
    pages = sorted(int(name.split()[1]) for name in found if name.startswith("best "))
    fits = {page: fit_runs(found[f"best {page}"]) for page in pages}
    lines += ["static constexpr FitRun fit_runs[]{", *rows([run for page in pages for run in fits[page]], 12), "};"]
    lines.append("// Where each page's runs begin, and how many they are.")
    places, at = [], 0
    for page in pages:
        places.append((page, at, len(fits[page])))
        at += len(fits[page])
    lines += ["static constexpr FitPage fit_pages[]{", *("\t{%d, %d, %d}," % place for place in places), "};"]
    with open(sys.argv[2], "w", encoding="ascii") as output:
        output.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
