"""Writes compiled help files (.chm) for the tests: a directory of names, a plain section and one compressed with LZX.

Usage: help_fixtures.py OUTPUT.chm [FOLDER]
Every file below FOLDER goes in compressed; without a folder it is the book of the tests. Files whose names begin with # or $ are the
compiler's own and stay plain.
"""
import struct
import sys
from pathlib import Path

FRAME = 0x8000
RESET = 2
SLOTS = 32
CHUNK = 0x1000


class Bits:
    """Sixteen bits at a time, the highest first."""

    def __init__(self):
        self.out = bytearray()
        self.value = 0
        self.count = 0

    def put(self, value, count):
        for shift in range(count - 1, -1, -1):
            self.value = self.value << 1 | (value >> shift & 1)
            self.count += 1
            if self.count == 16:
                self.out += struct.pack("<H", self.value)
                self.value = self.count = 0

    def align(self):
        if self.count:
            self.put(0, 16 - self.count)


def slot_table():
    slots, base = [], 0
    for slot in range(SLOTS):
        extra = 0 if slot < 4 else (slot - 2) // 2
        slots.append((base, extra))
        base += 1 << extra
    return slots


def put_lengths(bits, previous, wanted):
    """The lengths of a code as steps from the previous ones, each step a code of its own with one bit."""
    steps = [(old - new) % 17 for old, new in zip(previous, wanted)]
    kinds = sorted(set(steps))
    kinds += [kind for kind in range(17) if kind not in kinds][:2 - len(kinds)]
    assert len(kinds) == 2
    kinds.sort()
    for kind in range(20):
        bits.put(1 if kind in kinds else 0, 4)
    for step in steps:
        bits.put(kinds.index(step), 1)


def compress(data):
    """Every other frame holds matches, those between them a block of plain bytes. Returns the stream and where its frames start."""
    slots = slot_table()
    bits, starts = Bits(), []
    lengths = [7] * 7 + [8] * 242
    for number in range(0, (len(data) + FRAME - 1) // FRAME):
        start = number * FRAME
        frame = data[start:start + FRAME]
        fresh = number % RESET == 0
        starts.append(len(bits.out))
        if fresh:
            bits.put(0, 1)
            main, tail, seen = [0] * 512, [0] * 249, {}
        if number % 4 == 3:
            bits.put(3, 3)
            bits.put(len(frame), 24)
            if bits.count:
                bits.align()
            else:
                bits.put(0, 16)
            bits.out += struct.pack("<3I", 1, 1, 1) + frame + b"\0" * (len(frame) & 1)
            continue
        bits.put(1, 3)
        bits.put(len(frame), 24)
        put_lengths(bits, main[:256], [9] * 256)
        put_lengths(bits, main[256:], [9] * 256)
        put_lengths(bits, tail, lengths)
        main, tail = [9] * 512, lengths
        at, end = start, start + len(frame)
        while at < end:
            key = data[at:at + 4]
            found = seen.get(key)
            seen[key] = at
            size = 0
            if found is not None and at - found < 0x10000 - 3:
                while size < 257 and at + size < end and data[found + size] == data[at + size]:
                    size += 1
            if size < 4:
                bits.put(data[at], 9)
                at += 1
                continue
            place = at - found + 2
            slot = max(index for index, (base, _) in enumerate(slots) if base <= place)
            bits.put(256 + slot * 8 + min(size - 2, 7), 9)
            if size >= 9:
                rest = size - 9
                bits.put(rest if rest < 7 else rest + 7, 7 if rest < 7 else 8)
            bits.put(place - slots[slot][0], slots[slot][1])
            at += size
        bits.align()
    return bytes(bits.out), starts


def number(value):
    out = [value & 0x7F]
    while value := value >> 7:
        out.append(value & 0x7F | 0x80)
    return bytes(reversed(out))


def directory(entries):
    chunks, lines, size = [], [], 0
    for name, section, offset, length in sorted(entries, key=lambda entry: entry[0].lower()):
        text = name.encode()
        line = number(len(text)) + text + number(section) + number(offset) + number(length)
        if size + len(line) > CHUNK - 0x14 - 2 - 2 * (len(lines) // 5 + 1):
            chunks.append(lines)
            lines, size = [], 0
        lines.append((text, line))
        size += len(line)
    chunks.append(lines)
    out = []
    for index, lines in enumerate(chunks):
        body = b"".join(line for _, line in lines)
        places, at = [], 0
        for count, (_, line) in enumerate(lines):
            if count and count % 5 == 0:
                places.append(at)
            at += len(line)
        free = CHUNK - 0x14 - len(body)
        quick = b"".join(struct.pack("<H", place) for place in reversed(places)) + struct.pack("<H", len(lines))
        head = struct.pack("<4sIIii", b"PMGL", free, 0, index - 1, index + 1 if index + 1 < len(chunks) else -1)
        out.append(head + body + b"\0" * (free - len(quick)) + quick)
    leaves, root = len(out), -1
    if leaves > 1:
        body = b"".join(number(len(lines[0][0])) + lines[0][0] + number(index) for index, lines in enumerate(chunks))
        free = CHUNK - 8 - len(body)
        root = leaves
        out.append(struct.pack("<4sI", b"PMGI", free) + body + b"\0" * (free - 2) + struct.pack("<H", leaves))
    store = bytes.fromhex("6A92025D2E21D0119DF900A0C922E6EC")
    head = struct.pack("<4s5I", b"ITSP", 1, 0x54, 0x0A, CHUNK, 2)
    head += struct.pack("<IiiiiII", 1 if root < 0 else 2, root, 0, leaves - 1, -1, len(out), 0x409)
    head += store + struct.pack("<Iiii", 0x54, -1, -1, -1)
    return head + b"".join(out)


def compile_help(files):
    """The bytes of a help file with these files, whose names start with a slash."""
    plain, packed, entries = bytearray(), bytearray(), []

    def add_plain(name, data):
        entries.append((name, 0, len(plain), len(data)))
        plain.extend(data)

    folders = {"/"}
    for name in sorted(files):
        folders.update(name[:at + 1] for at in range(len(name)) if name[at] == "/")
        if name[1] in "#$":
            add_plain(name, files[name])
        else:
            entries.append((name, 1, len(packed), len(files[name])))
            packed.extend(files[name])
    entries.extend((folder, 0, 0, 0) for folder in folders)
    stream, starts = compress(bytes(packed))
    section = "::DataSpace/Storage/MSCompressed/"
    names = ["Uncompressed", "MSCompressed"]
    table = b"".join(struct.pack("<H", len(name)) + (name + "\0").encode("utf-16-le") for name in names)
    add_plain("::DataSpace/NameList", struct.pack("<HH", (len(table) + 4) // 2, len(names)) + table)
    add_plain(section + "Content", stream)
    add_plain(section + "ControlData", struct.pack("<I4s5I", 6, b"LZXC", 2, RESET, 2, 1, 0))
    add_plain(section + "SpanInfo", struct.pack("<Q", len(packed)))
    transform = "{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}"
    add_plain(section + "Transform/List", (transform[:19]).encode("utf-16-le"))
    reset = struct.pack("<IIIIQQQ", 2, len(starts), 8, 0x28, len(packed), len(stream), FRAME)
    add_plain(section + "Transform/" + transform + "/InstanceData/ResetTable", reset + b"".join(struct.pack("<Q", start) for start in starts))
    listing = directory(entries)
    head = struct.pack("<4s5I", b"ITSF", 3, 0x60, 1, 0x20240229, 0x409)
    head += bytes.fromhex("10FD017CAA7BD0119E0C00A0C922E6EC11FD017CAA7BD0119E0C00A0C922E6EC")
    head += struct.pack("<5Q", 0x60, 0x18, 0x78, len(listing), 0x78 + len(listing))
    head += struct.pack("<IIQII", 0x1FE, 0, 0x78 + len(listing) + len(plain), 0, 0)
    return head + listing + bytes(plain)


def settings(title, topic):
    """The compiler's #SYSTEM: numbered values, among them the first page and the title of the window."""
    values = [(10, struct.pack("<I", 0x20240229)), (9, b"HHA Version 4.74.8702\0"), (0, b"book.hhc\0"), (1, b"book.hhk\0"),
              (2, topic.encode() + b"\0"), (3, title.encode("cp1252") + b"\0"), (5, b"book\0"), (6, b"book\0")]
    return struct.pack("<I", 3) + b"".join(struct.pack("<HH", code, len(value)) + value for code, value in values)


def windows(strings):
    """The compiler's #WINDOWS: one window of three panes, whose texts are places in #STRINGS."""
    properties = 0x20 | 0x100 | 0x40000
    row = struct.pack("<8I", 0xC4, 0, strings("book"), 0x2 | 0x10 | 0x20 | 0x100, properties, strings("Book of Tests"), 0, 0)
    row += struct.pack("<4iI", 40, 30, 740, 530, 0) + b"\0" * 24 + struct.pack("<I", 220) + b"\0" * 16
    row += struct.pack("<4I", strings("book.hhc"), strings("book.hhk"), strings("start.htm"), strings("start.htm"))
    row += struct.pack("<I", 0x2 | 0x4 | 0x8 | 0x40)
    row += b"\0" * (0xC4 - len(row))
    return struct.pack("<II", 1, len(row)) + row


def compiled(numbers):
    """The files the compiler adds of itself: the window, the numbers of pages and the texts both point at."""
    texts = bytearray(b"\0")

    def strings(text):
        place = texts.find(b"\0" + text.encode() + b"\0")
        if place >= 0:
            return place + 1
        texts.extend(text.encode() + b"\0")
        return len(texts) - len(text) - 1

    window = windows(strings)
    table = b"".join(struct.pack("<II", number, strings(page)) for number, page in numbers)
    return {"/#WINDOWS": window, "/#IVB": struct.pack("<I", len(table)) + table, "/#STRINGS": bytes(texts)}


def sitemap(items):
    lines = ['<!DOCTYPE HTML PUBLIC "-//IETF//DTD HTML//EN">', "<HTML><HEAD></HEAD><BODY>", "<UL>"]
    for depth, name, page in items:
        while depth > lines.count("<UL>") - lines.count("</UL>") - 1:
            lines.append("<UL>")
        while depth < lines.count("<UL>") - lines.count("</UL>") - 1:
            lines.append("</UL>")
        local = f'<param name="Local" value="{page}">' if page else ""
        lines.append(f'<LI> <OBJECT type="text/sitemap"><param name="Name" value="{name}">{local}</OBJECT>')
    lines += ["</UL>"] * (lines.count("<UL>") - lines.count("</UL>")) + ["</BODY></HTML>"]
    return "\r\n".join(lines).encode("cp1252")


def book():
    page = "<html><head><title>{0}</title><link rel=stylesheet href='{1}book.css'></head><body><h1>{0}</h1>{2}</body></html>"
    numbers = "".join(f"line {line} of the numbers, {line * line % 9973}\r\n" for line in range(6000))
    keywords = '<object type="application/x-oleobject" classid="clsid:1e2a7bd0-dab9-11d0-b93a-00c04fc99f9e">' \
               '<param name="ALink Name" value="ends; last page"></object>'
    return {
        "/#SYSTEM": settings("Raven Test Book", "start.htm"),
        "/start.htm": page.format("Start", "", "<p>Read <a href='pages/second.htm#end'>the second page</a>.</p>").encode(),
        "/book.css": b"h1 { color: #804020; }\r\n",
        "/pages/second.htm": page.format("Second", "../", "<p>Back to <a href='../start.htm'>the start</a>.</p><a name=end>" + keywords).encode(),
        "/pages/with space.htm": page.format("Space", "../", "").encode(),
        "/data/numbers.txt": numbers.encode(),
        "/cshelp.txt": b".topic 7\r\nThe seventh line of help.\r\n\r\n.topic 0x10\r\nThe sixteenth.\r\n",
        **compiled([(1001, "start.htm"), (1002, "pages/second.htm")]),
        "/book.hhc": sitemap([(0, "Start", "start.htm"), (0, "More pages", None), (1, "Second", "pages/second.htm")]),
        "/book.hhk": sitemap([(0, "start", "start.htm"), (0, "second", "pages/second.htm")]),
    }


def main():
    output = Path(sys.argv[1])
    if len(sys.argv) < 3:
        output.write_bytes(compile_help(book()))
        return
    folder = Path(sys.argv[2])
    files = {"/" + path.relative_to(folder).as_posix(): path.read_bytes() for path in folder.rglob("*") if path.is_file()}
    output.write_bytes(compile_help(files))


if __name__ == "__main__":
    main()
