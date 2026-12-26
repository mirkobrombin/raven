#!/usr/bin/env python3
"""Generate native/upstream/unicode/directions.inc: how characters run, mirror and join in texts written from either side.

The data comes from the Unicode Character Database as Python's unicodedata module carries it.

usage: generate-text-directions.py OUTPUT.inc
"""
import sys
import unicodedata

NAMES = {
    "L": "left", "R": "right", "AL": "arabic", "EN": "european_number", "ES": "european_separator", "ET": "european_terminator",
    "AN": "arabic_number", "CS": "common_separator", "NSM": "mark", "BN": "boundary", "B": "paragraph", "S": "segment", "WS": "blank",
    "ON": "neutral", "LRE": "left_embedding", "LRO": "left_override", "RLE": "right_embedding", "RLO": "right_override",
    "PDF": "embedding_end",
}
SWAPS = (("LEFT", "RIGHT"), ("LESS-THAN", "GREATER-THAN"), ("SUBSET", "SUPERSET"), ("PRECEDES", "SUCCEEDS"))


def direction(code):
    text = chr(code)
    # Uniscribe takes the isolates and lone halves of pairs for letters, and the control characters for ends of paragraphs.
    if 0x2066 <= code <= 0x2069 or 0xd800 <= code <= 0xdfff:
        return "left"
    if unicodedata.category(text) == "Cc":
        return "segment" if code in (0x09, 0x0b, 0x1f) else "paragraph"
    return NAMES.get(unicodedata.bidirectional(text))


def mirrored(code):
    if not unicodedata.mirrored(chr(code)):
        return None
    name = unicodedata.name(chr(code), "")
    for one, other in SWAPS:
        swapped = name.replace(one, "\0").replace(other, one).replace("\0", other)
        if swapped == name:
            continue
        try:
            found = ord(unicodedata.lookup(swapped))
        except KeyError:
            continue
        if unicodedata.mirrored(chr(found)):
            return found
    return None


def main():
    ranges = []
    for code in range(0x110000):
        kind = direction(code)
        if kind and ranges and ranges[-1][1] + 1 == code and ranges[-1][2] == kind:
            ranges[-1][1] = code
        elif kind:
            ranges.append([code, code, kind])
    mirrors = [(code, mirrored(code)) for code in range(0x10000)]
    order = {"<isolated>": 0, "<final>": 1, "<initial>": 2, "<medial>": 3}
    forms, joined, composed = {}, {}, []
    for code in range(0xfb1d, 0xff00):
        fields = unicodedata.decomposition(chr(code)).split()
        if not fields:
            continue
        if fields[0] in order:
            parts = tuple(int(field, 16) for field in fields[1:])
            if len(parts) == 1:
                forms.setdefault(parts[0], [0] * 4)[order[fields[0]]] = code
            elif len(parts) == 2 and 0xfef5 <= code <= 0xfefc:
                joined.setdefault(parts, [0] * 4)[order[fields[0]]] = code
        elif not fields[0].startswith("<") and len(fields) == 2 and code <= 0xfb4f:
            composed.append((int(fields[0], 16), int(fields[1], 16), code))

    def lines(items, per_line):
        return "\n".join("\t" + " ".join(items[at:at + per_line]) for at in range(0, len(items), per_line))

    with open(sys.argv[1], "w") as out:
        out.write(f"// Unicode {unicodedata.unidata_version} directions and joined forms, made by scripts/generate-text-directions.py.\n")
        out.write("constexpr DirectionRange direction_ranges[] = {\n")
        out.write(lines([f"{{0x{a:x}, 0x{b:x}, TextDirection::{kind}}}," for a, b, kind in ranges], 3) + "\n};\n")
        out.write("constexpr CharacterPair mirrored_characters[] = {\n")
        out.write(lines([f"{{0x{a:x}, 0x{b:x}}}," for a, b in mirrors if b], 8) + "\n};\n")
        out.write("// The forms of a letter alone, at the end, at the start and in the middle of a word.\n")
        out.write("constexpr LetterForms letter_forms[] = {\n")
        out.write(lines([f"{{0x{a:x}, {{0x{f[0]:x}, 0x{f[1]:x}, 0x{f[2]:x}, 0x{f[3]:x}}}}}," for a, f in sorted(forms.items())], 4) + "\n};\n")
        out.write("constexpr JoinedLetters joined_letters[] = {\n")
        out.write(lines([f"{{0x{a:x}, 0x{b:x}, 0x{f[0]:x}, 0x{f[1]:x}}}," for (a, b), f in sorted(joined.items())], 4) + "\n};\n")
        out.write("constexpr MarkedLetter marked_letters[] = {\n")
        out.write(lines([f"{{0x{a:x}, 0x{b:x}, 0x{c:x}}}," for a, b, c in sorted(composed)], 6) + "\n};\n")


if __name__ == "__main__":
    main()
