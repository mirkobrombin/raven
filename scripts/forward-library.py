#!/usr/bin/env python3
"""Write libraries that pass every name of another one on to it.

The runtime libraries of Visual C++ .NET to 2013 and the support library of the later ones export the names of one C runtime, which the
runtime's own component has them all of. A program that brings none of them gets one of these: a library of its name with an export
directory and nothing else, whose exports are forwarders.

The runtimes of 2010 to 2013 also held the Concurrency Runtime, which is a library of its own since: --part adds the names of a component
that have a word in them.

usage: forward-library.py [--also NAME=LIBRARY.NAME]... [--part COMPONENT.DLL TARGET WORD]... COMPONENT.DLL TARGET OUTPUT_DIR NAME...
"""

from pathlib import Path
import struct
import sys

FILE_ALIGNMENT, SECTION_ALIGNMENT, HEADERS = 0x200, 0x1000, 0x400


def exports(path):
    """The width of a library and the names it exports."""
    data = path.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, optional = struct.unpack_from("<H", data, pe + 6)[0], pe + 24
    wide = struct.unpack_from("<H", data, optional)[0] == 0x20B
    table = optional + struct.unpack_from("<H", data, pe + 20)[0]

    def place(address):
        for index in range(sections):
            size, start, stored, offset = struct.unpack_from("<4I", data, table + 40 * index + 8)
            if start <= address < start + max(size, stored):
                return address - start + offset
        raise SystemExit(f"{path}: address {address:#x} lies in no section")

    directory = place(struct.unpack_from("<I", data, optional + (112 if wide else 96))[0])
    count, names = struct.unpack_from("<I", data, directory + 24)[0], struct.unpack_from("<I", data, directory + 32)[0]
    found = []
    for address in struct.unpack_from(f"<{count}I", data, place(names)):
        start = place(address)
        found.append(data[start:data.index(b"\0", start)].decode("ascii"))
    return wide, found


def padded(data, size):
    return data + b"\0" * (-len(data) % size)


def library(name, wide, forwards):
    """The library's file: headers, an export directory whose addresses are the names they go on to, and relocations of nothing."""
    names = sorted(forwards, key=lambda text: text.encode("ascii"))
    count, base = len(names), SECTION_ALIGNMENT
    functions, pointers, ordinals = 40, 40 + 4 * count, 40 + 8 * count
    text, places = bytearray(), {}
    start = base + ordinals + 2 * count
    for value in [name] + names + [forwards[one] for one in names]:
        if value not in places:
            places[value] = start + len(text)
            text += value.encode("ascii") + b"\0"
    directory = struct.pack("<2I2H7I", 0, 0, 0, 0, places[name], 1, count, count, base + functions, base + pointers, base + ordinals)
    directory += struct.pack(f"<{count}I", *(places[forwards[one]] for one in names)) + struct.pack(f"<{count}I", *(places[one] for one in names))
    directory += struct.pack(f"<{count}H", *range(count)) + bytes(text)
    relocations = struct.pack("<2I2H", base, 12, 0, 0)
    relocation_base = base + len(padded(directory, SECTION_ALIGNMENT))
    image_size = relocation_base + SECTION_ALIGNMENT
    stored = [padded(directory, FILE_ALIGNMENT), padded(relocations, FILE_ALIGNMENT)]
    dos = b"MZ" + b"\0" * 58 + struct.pack("<I", 64)
    header = b"PE\0\0" + struct.pack("<2H3I2H", 0x8664 if wide else 0x14C, 2, 0, 0, 0, 240 if wide else 224, 0x2022 if wide else 0x2102)
    optional = struct.pack("<H2B5I", 0x20B if wide else 0x10B, 14, 0, 0, sum(map(len, stored)), 0, 0, base)
    optional += struct.pack("<Q", 0x180000000) if wide else struct.pack("<2I", base, 0x10000000)
    optional += struct.pack("<2I6H4I2H", SECTION_ALIGNMENT, FILE_ALIGNMENT, 6, 0, 0, 0, 6, 0, 0, image_size, HEADERS, 0, 2, 0x140)
    optional += struct.pack("<4Q2I" if wide else "<4I2I", 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
    directories = [(0, 0)] * 16
    directories[0], directories[5] = (base, len(directory)), (relocation_base, len(relocations))
    optional += b"".join(struct.pack("<2I", *entry) for entry in directories)
    sections, offset = b"", HEADERS
    for title, address, data, kept, flags in ((b".rdata", base, directory, stored[0], 0x40000040),
                                              (b".reloc", relocation_base, relocations, stored[1], 0x42000040)):
        sections += struct.pack("<8s4I2I2HI", title, len(data), address, len(kept), offset, 0, 0, 0, 0, flags)
        offset += len(kept)
    return padded(dos + header + optional + sections, HEADERS) + b"".join(stored)


def main():
    arguments, also = sys.argv[1:], {}
    while arguments and arguments[0] in ("--also", "--part"):
        if arguments[0] == "--also":
            name, _, target = arguments[1].partition("=")
            also[name], arguments = target, arguments[2:]
        else:
            component, target, word = arguments[1:4]
            also |= {name: f"{target}.{name}" for name in exports(Path(component))[1] if word in name}
            arguments = arguments[4:]
    if len(arguments) < 4:
        raise SystemExit(__doc__)
    component, target, output, names = Path(arguments[0]), arguments[1], Path(arguments[2]), arguments[3:]
    wide, known = exports(component)
    forwards = also | {name: f"{target}.{name}" for name in known if not name.startswith("raven_")}
    # What the runtimes of 2012 and 2013 answer in their own way, the older ones as msvcrt.dll does. On 64 bits that library is a copy of the
    # component with a state of its own.
    own = "raven_msvcr110_"
    home = target if wide else "ucrtbase"
    later = {name[len(own):]: f"{home}.{name}" for name in known if name.startswith(own)}
    output.mkdir(parents=True, exist_ok=True)
    for name in names:
        (output / name).write_bytes(library(name, wide, forwards | later if name.startswith(("msvcr110", "msvcr120")) else forwards))


if __name__ == "__main__":
    main()
