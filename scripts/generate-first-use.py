#!/usr/bin/env python3
"""Write the entries that load a shared library when one of its functions is first called.

A library a program is linked with is mapped and bound at every start. The assembly written here defines each function the library exports
instead: the entry jumps to the function through a slot, and a slot still empty has the library loaded first (see native/cpu/first_use.S).

usage: generate-first-use.py OBJDUMP LIBRARY OUTPUT.S
"""

import re
import subprocess
import sys


def main():
    objdump, library, output = sys.argv[1:]
    text = subprocess.run([objdump, "-p", "-T", library], capture_output=True, text=True, check=True).stdout
    soname = re.search(r"^\s*SONAME\s+(\S+)$", text, re.MULTILINE)
    # What the library itself exports, the weak ones too, and neither what it takes from others nor data.
    names = sorted({line.split()[-1] for line in text.splitlines()
                    if re.match(r"[0-9a-f]+ [gw].{4}[DF ]F ", line) and "*UND*" not in line})
    if not soname or not names:
        raise SystemExit(f"{library} is not a shared library with functions")
    lines = ["\t.intel_syntax noprefix", "\t.text"]
    for index, name in enumerate(names):
        lines += ["\t.balign 16", f"\t.globl {name}", f"\t.hidden {name}", f"\t.type {name}, @function", f"{name}:", "\tendbr64",
                  f"\tmov r11, qword ptr [rip + .Lslots + {index * 8}]", "\ttest r11, r11", "\tjz 1f", "\tjmp r11",
                  f"1:\tpush {index}", "\tlea r11, [rip + .Llibrary]", "\tjmp raven_first_use_enter", f"\t.size {name}, . - {name}"]
    # The table holds offsets from its own start, so that nothing of it is relocated at a start.
    lines += ["\t.section .rodata", "\t.balign 4", ".Llibrary:", "\t.long .Lslots - .Llibrary", "\t.long .Lsoname - .Llibrary"]
    lines += [f"\t.long .Lname{index} - .Llibrary" for index in range(len(names))]
    lines += [".Lsoname:", f'\t.asciz "{soname[1]}"']
    for index, name in enumerate(names):
        lines += [f".Lname{index}:", f'\t.asciz "{name}"']
    lines += ["\t.bss", "\t.balign 8", ".Lslots:", f"\t.zero {len(names) * 8}", '\t.section .note.GNU-stack, "", @progbits', ""]
    with open(output, "w") as file:
        file.write("\n".join(lines))


if __name__ == "__main__":
    main()
