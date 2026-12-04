#!/usr/bin/env python3
"""Writes the C sources of Raven's Windows.UI.Xaml.dll: the faces through which the objects of microsoft-ui-xaml answer the interfaces
of Windows.UI.Xaml, and those through which an app's own objects answer microsoft-ui-xaml's.

Windows.UI.Xaml (UWP) and Microsoft.UI.Xaml (WinUI 3) are the same API: WinUI 3 merged each interface's versions into one and moved the
namespaces. A face presents one interface over the interfaces of a target object that hold the same methods on the other side; each of
its methods calls the twin with the same name and signature, once the namespaces are swapped, and converts what crosses: an object of
one side becomes the other side's by QueryInterface, and when the object does not know the other side's interface, by a face of it.
The faces of generic interfaces, IVector<UIElement> and its kin, convert their elements the same way.

The metadata comes from two places: Windows.winmd for Windows.UI.Xaml, as the windows-rs project distributes it (MIT OR Apache-2.0,
used under MIT), and the Microsoft.UI.Xaml.winmd that Raven's own build of microsoft-ui-xaml writes, which describes what that build
holds."""

import argparse
import hashlib
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import winmd

# The namespace of a generic instance's identifier, as the type system specifies.
PINTERFACE = bytes.fromhex("11f47ad57b7342c0abae878b1e16adee")
PRIMITIVES = {"bool": "b1", "char16": "c2", "u8": "u1", "i16": "i2", "u16": "u2", "i32": "i4", "u32": "u4", "i64": "i8", "u64": "u8",
              "f32": "f4", "f64": "f8", "string": "string", "object": "cinterface(IInspectable)"}
# The namespaces each side names the same types in.
SWAPPED = (("Windows.UI.Xaml", "Microsoft.UI.Xaml"), ("Windows.UI.Composition", "Microsoft.UI.Composition"),
           ("Windows.UI.Text", "Microsoft.UI.Text"), ("Windows.UI.Input", "Microsoft.UI.Input"))


# Every type name the metadata defines: a Windows type whose name has no Microsoft twin stays the same on both sides.
KNOWN = set()


def to_microsoft(name):
    for windows, microsoft in SWAPPED:
        if name == windows or name.startswith(windows + "."):
            twin = microsoft + name[len(windows):]
            return twin if twin in KNOWN else name
    return name


def parse(text):
    """A type from the text a generic instance's name has in the metadata: IMap`2<string, string>."""
    def one(at):
        end = at
        while end < len(text) and text[end] not in "<>, ":
            end += 1
        name = text[at:end]
        if end < len(text) and text[end] == "<":
            arguments, end = [], end + 1
            while True:
                argument, end = one(end)
                arguments.append(argument)
                if text[end] == ">":
                    end += 1
                    break
                end += 2
            return winmd.Type("generic", name, tuple(arguments)), end
        if name in PRIMITIVES:
            return winmd.Type("primitive", name), end
        return winmd.Type("named", name), end
    return one(0)[0]


def iid_of(signature):
    digest = bytearray(hashlib.sha1(PINTERFACE + signature.encode()).digest()[:16])
    digest[6] = (digest[6] & 0x0f) | 0x50
    digest[8] = (digest[8] & 0x3f) | 0x80
    first, second, third = int.from_bytes(digest[0:4], "big"), int.from_bytes(digest[4:6], "big"), int.from_bytes(digest[6:8], "big")
    rest = digest[8:].hex()
    return f"{first:08x}-{second:04x}-{third:04x}-{rest[:4]}-{rest[4:]}"


