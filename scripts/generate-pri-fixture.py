#!/usr/bin/env python3
"""Write the package resource index (resources.pri, format mrm_pri2) the ResourceLoader and ResourceManager tests read.

Its primary map, ms-appx://RavenTest/, holds strings under Resources and Errors in the languages that pick each one in its own way for
a user who reads English (United States): an exact language, a language without a region, a language that is used only because it is
the one the app was written in (its qualifier has a fallback score), and strings with no qualifier at all. The values are kept in the
three ways a map keeps them: as UTF-16 in a data item section, as a blob there, and in the map itself in UTF-16, UTF-8 or ASCII. Under
Files a file of the package has one path for each display scale, and Resources/Blob is embedded data."""

import argparse
import struct
import zlib

# Qualifier types and value types, as the index numbers them.
LANGUAGE, SCALE = 0, 2
STRING, EMBEDDED, UTF8_STRING, ASCII_STRING, ASCII_PATH = 0, 2, 4, 3, 5
VALUE_TYPES = [STRING, UTF8_STRING, ASCII_STRING, ASCII_PATH, EMBEDDED]

# The scopes and items under the root, each item with its decision.
TREE = [
    ("Resources", [("Greeting", 1), ("Only", 0), ("Utf8", 0), ("Fallback", 2), ("Nested", [("Deep", 0)]), ("Blob", 0)]),
    ("Errors", [("Message", 3)]),
    ("Files", [("Assets", [("logo.txt", 4)])]),
]
# Distinct qualifiers: the type, the value and its fallback score (nonzero for the language the app was written in).
QUALIFIERS = [(LANGUAGE, "EN-US", 500), (LANGUAGE, "IT-IT", 0), (LANGUAGE, "DE-DE", 500), (LANGUAGE, "EN", 0), (SCALE, "100", 0),
              (SCALE, "200", 0)]
# Qualifier sets, by qualifier; the first has none.
SETS = [[], [0], [1], [2], [3], [4], [5]]
# Decisions, by qualifier set.
DECISIONS = [[0], [1, 2], [2, 3], [2, 4], [5, 6]]
# Each item's candidates, in the order of its decision's qualifier sets: where the value is and what it is.
#   ("item", index): a string of the data item section; ("blob", index): one of its blobs; ("map", type, bytes): in the map.
VALUES = {
    "Resources/Greeting": [("item", 0), ("map", UTF8_STRING, "Ciao\0".encode("utf-8"))],
    "Resources/Only": [("item", 1)],
    "Resources/Utf8": [("map", UTF8_STRING, "Grüße\0".encode("utf-8"))],
    "Resources/Fallback": [("map", STRING, "Ciao di riserva\0".encode("utf-16-le")), ("blob", 0)],
    "Resources/Nested/Deep": [("map", ASCII_STRING, b"deep value\0")],
    "Resources/Blob": [("embedded", 1)],
    "Errors/Message": [("map", UTF8_STRING, "Errore\0".encode("utf-8")), ("item", 2)],
    "Files/Assets/logo.txt": [("map", ASCII_PATH, b"Assets\\logo.scale-100.txt\0"), ("map", ASCII_PATH, b"Assets\\logo.scale-200.txt\0")],
}
DATA_STRINGS = ["Hello\0", "plain\0", "Error\0"]
DATA_BLOBS = ["Hallo\0".encode("utf-16-le"), bytes([0, 1, 2, 0xfe, 0xff])]


def pad8(data):
    return data + b"\0" * (-len(data) % 8)


def utf16(text):
    return text.encode("utf-16-le")


def nodes():
    """The scopes and items breadth first, the children of each scope next to one another: (name, full name, parent node, is scope,
    decision)."""
    found = [("", "", 0, True, None)]
    queue = [(0, TREE)]
    while queue:
        parent, children = queue.pop(0)
        prefix = found[parent][1]
        for name, content in children:
            full = f"{prefix}/{name}" if prefix else name
            if isinstance(content, list):
                found.append((name, full, parent, True, None))
                queue.append((len(found) - 1, content))
            else:
                found.append((name, full, parent, False, content))
    return found


def schema(tree):
    unique, simple = "ms-appx://RavenTest/\0", "RavenTest\0"
    # The names are followed by more nulls until the tables after them start on 8 bytes, as the index lays them out.
    while (46 + 2 * (len(unique) + len(simple))) % 8:
        simple += "\0"
    scopes = [index for index, node in enumerate(tree) if node[3]]
    items = [index for index, node in enumerate(tree) if not node[3]]
    number = {node: scopes.index(node) if tree[node][3] else items.index(node) for node in range(len(tree))}
    names = b""
    offsets = {}
    for index, (name, *_rest) in enumerate(tree):
        if name:
            offsets[index] = len(names) // 2
            names += utf16(name + "\0")
    infos = b""
    for index, (name, full, parent, is_scope, _decision) in enumerate(tree):
        path = len("\\" + full.replace("/", "\\")) if name else 0
        infos += struct.pack("<HHHBBHH", parent, path, ord(name[0].upper()) if name else 0, len(name), 0x10 if is_scope else 0,
                             offsets.get(index, 0), number[index])
    children = b""
    for scope in scopes:
        kids = [index for index, node in enumerate(tree) if node[2] == scope and index != scope]
        children += struct.pack("<HHHH", scope, len(kids), kids[0] if kids else 0, 0)
    items_table = b"".join(struct.pack("<H", node) for node in items)
    names_data = struct.pack("<HHIIII", max(len(node[1]) + 1 for node in tree), 0, len(tree), len(scopes), len(items), len(names) // 2)
    body = infos + children + items_table + names
    total = len(pad8(names_data + struct.pack("<I", 0) + body))
    names_data += struct.pack("<I", total)

    # The checksum Windows keeps of the schema: the CRC-32 of its names, lower case, in the order of the file.
    def counted(text):
        data = utf16(text.lower() + "\0")
        return struct.pack("<I", len(data)) + data

    checksum = zlib.crc32(counted(unique.rstrip("\0")) + counted(simple.rstrip("\0")) + struct.pack("<HHIII", 1, 0, 0, 0, 1) + struct.pack("<I", len(scopes)) +
                          b"".join(counted(tree[node][1]) for node in scopes) + struct.pack("<III", 0, 0, 1) + struct.pack("<I", len(items)) +
                          b"".join(counted(tree[node][1]) for node in items))
    header = struct.pack("<HHHH", 1, len(unique), len(simple), 0) + b"[def_hnames]   \0"
    header += struct.pack("<HHIIII", 1, 0, 0, checksum, len(scopes), len(items)) + utf16(unique) + utf16(simple) + struct.pack("<H", 0)
    return pad8(header + names_data + body), [tree[node][1] for node in items]


def decisions():
    texts = b""
    distinct = b""
    for kind, value, _score in QUALIFIERS:
        distinct += struct.pack("<HHHHI", kind + 1, kind, 0, 0, len(texts) // 2)
        texts += utf16(value + "\0")
    qualifiers = b"".join(struct.pack("<HHHH", index, 700, score, 0) for index, (_kind, _value, score) in enumerate(QUALIFIERS))
    table = []
    set_runs = b""
    for members in SETS:
        set_runs += struct.pack("<HH", len(table), len(members))
        table += members
    decision_runs = b""
    for members in DECISIONS:
        decision_runs += struct.pack("<HH", len(table), len(members))
        table += members
    header = struct.pack("<6H", len(QUALIFIERS), len(QUALIFIERS), len(SETS), len(DECISIONS), len(table), len(texts) // 2)
    return pad8(header + decision_runs + set_runs + qualifiers + distinct + struct.pack(f"<{len(table)}H", *table) + texts)


def data_items():
    data = b""
    strings = b""
    for text in DATA_STRINGS:
        strings += struct.pack("<HH", len(data), len(utf16(text)))
        data += utf16(text)
    blobs = b""
    for blob in DATA_BLOBS:
        blobs += struct.pack("<II", len(data), len(blob))
        data += blob
    return pad8(struct.pack("<IHHI", 0, len(DATA_STRINGS), len(DATA_BLOBS), len(data)) + strings + blobs + data)


def resource_map(items, data_section):
    infos = b""
    candidates = b""
    strings = b""
    count = 0
    tree = nodes()
    decision_of = {node[1]: node[4] for node in tree if not node[3]}
    for name in items:
        infos += struct.pack("<HH", decision_of[name], count)
        for value in VALUES[name]:
            if value[0] == "item":
                candidates += struct.pack("<BBHHH", 1, VALUE_TYPES.index(STRING), 0, value[1], data_section)
            elif value[0] in ("blob", "embedded"):
                kind = STRING if value[0] == "blob" else EMBEDDED
                candidates += struct.pack("<BBHHH", 1, VALUE_TYPES.index(kind), 0, len(DATA_STRINGS) + value[1], data_section)
            else:
                candidates += struct.pack("<BBHI", 0, VALUE_TYPES.index(value[1]), len(value[2]), len(strings))
                strings += value[2]
            count += 1
    # The first items share one group of item infos; the last stands alone, named by a group number past the last group.
    groups = struct.pack("<HH", len(items) - 1, 0)
    runs = struct.pack("<HH", 0, 0) + struct.pack("<HH", len(items) - 1, 1 + len(items) - 1)
    types = b"".join(struct.pack("<II", 4, kind) for kind in VALUE_TYPES)
    header = struct.pack("<8H4I", 0, 0, 1, 0, 2, len(VALUE_TYPES), 2, 1, len(items), count, len(strings), 0)
    return pad8(header + types + runs + groups + infos + candidates + strings)


def descriptor():
    # One section of each kind: schema 1, decision info 2, resource map 3 (the primary one), data items 4.
    return pad8(struct.pack("<10H", 0, 0xffff, 0, 1, 1, 1, 3, 0, 1, 0) + struct.pack("<4H", 1, 2, 3, 4))


def section(identifier, content):
    length = 32 + len(content) + 8
    return identifier + struct.pack("<IHHII", 0, 0, 0, length, 0) + content + struct.pack("<II", 0xdef5fade, length)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output")
    args = parser.parse_args()
    names, items = schema(nodes())
    sections = [(b"[mrm_pridescex]\0", descriptor()), (b"[mrm_hschemaex] ", names), (b"[mrm_decn_info]\0", decisions()),
                (b"[mrm_res_map2_]\0", resource_map(items, 4)), (b"[mrm_dataitem] \0", data_items())]
    blocks = [section(identifier, content) for identifier, content in sections]
    start = 32 + 32 * len(blocks)
    toc = b""
    offset = 0
    for (identifier, _content), block in zip(sections, blocks):
        toc += identifier + struct.pack("<HHIII", 0, 0, 0, offset, len(block))
        offset += len(block)
    total = start + offset + 16
    header = b"mrm_pri2" + struct.pack("<HHIIIHHI", 0, 1, total, 32, start, len(blocks), 0xffff, 0)
    with open(args.output, "wb") as file:
        file.write(header + toc + b"".join(blocks) + struct.pack("<II", 0xdefffade, total) + b"mrm_pri2")


if __name__ == "__main__":
    main()
