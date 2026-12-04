#!/usr/bin/env python3
"""Writes native/guest/raven-composition/microsoft_identities.h: for each Windows.UI.Composition interface Raven's compositor answers,
the identifier its Microsoft.UI.Composition twin has, from Microsoft's metadata as the windows-rs project distributes it (MIT OR
Apache-2.0, used under MIT). Microsoft.UI.Composition is the same API under another namespace: where the twin's methods have the same
names, order and types, one table serves both, and the compositor answers the twin's identifier with it. A listed interface whose twin
differs stops the script; those get tables of their own, or, when the twin only lacks one method, the same table without it. With --check, the committed header is compared with what the pinned metadata
gives instead."""

import argparse
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import downloads
import winmd

REVISION = "58217a690d6256ee229044a174de67d72d28bc35"
SOURCE = f"https://raw.githubusercontent.com/microsoft/windows-rs/{REVISION}/crates"
WINDOWS = (f"{SOURCE}/libs/default/Windows.winmd", "734989decbeedd83d514794b5d4cc2a94edf735d18b7b5d24b7a76443e8826b5")
MICROSOFT = (f"{SOURCE}/tools/reactor-metadata/winmd/Microsoft.UI.winmd", "f70326853a3244cbdc647e690e538d1769752136df8548dacb2e0f8c804327b1")
ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / "native/guest/raven-composition/microsoft_identities.h"
# The Windows.UI.Composition interfaces whose tables serve their twins too.
INTERFACES = ("IVisual", "IContainerVisual", "ISpriteVisual", "IVisualCollection", "ICompositionBrush", "ICompositionColorBrush",
              "ICompositionSurfaceBrush", "ICompositionSurface", "ICompositionGraphicsDevice", "ICompositionDrawingSurface",
              "ICompositionClip", "IInsetClip", "ICompositionPropertySet", "ICompositionScopedBatch", "ICompositionEasingFunctionStatics",
              "ICompositionEasingFunction", "ILinearEasingFunction", "ICubicBezierEasingFunction", "IStepEasingFunction", "IBackEasingFunction",
              "IBounceEasingFunction", "ICircleEasingFunction", "IElasticEasingFunction", "IExponentialEasingFunction", "IPowerEasingFunction",
              "ISineEasingFunction", "ICompositor2", "ICompositor5", "ICompositor6")
# Listed interfaces the toolchain's headers do not declare: their tables start as stubs, written from the metadata.
STUBBED = ("ICompositor2", "ICompositor5", "ICompositor6")
# Structures passed by value, in the 32-bit words a 32-bit caller pushes for them.
STRUCTURES = {"Windows.Foundation.Numerics.Vector2": 2, "Windows.Foundation.Numerics.Vector3": 3, "Windows.Foundation.Numerics.Vector4": 4,
              "Windows.Foundation.Numerics.Quaternion": 4, "Windows.Foundation.Numerics.Matrix3x2": 6, "Windows.UI.Color": 1,
              "Windows.Foundation.TimeSpan": 2, "Windows.Foundation.Point": 2, "Windows.Foundation.Size": 2, "Windows.Foundation.Rect": 4}
# The interfaces whose twin lacks one of their methods, a Windows one the twin has no use for: the twin's table is theirs without it.
RESHAPED = ("ICompositionObject", "ICompositor")
# The namespaces whose types are the same on both sides: the twins' own, and the DirectX enumerations, which have the same values.
SAME = (("Microsoft.UI.Composition.", "Windows.UI.Composition."), ("Microsoft.Graphics.DirectX.", "Windows.Graphics.DirectX."))


def shape(definition):
    def name(kind):
        text = str(kind)
        for microsoft, windows in SAME:
            text = text.replace(microsoft, windows)
        return text
    return [(method.name, name(method.returns), [name(kind) for _, kind in method.parameters]) for method in definition.methods]


def words(kind, structures):
    if kind.kind == "array" and not kind.byref:
        return 2
    if kind.byref or kind.kind == "primitive":
        return 2 if not kind.byref and kind.name in ("i64", "u64", "f64") else 1
    if kind.name in STRUCTURES:
        return STRUCTURES[kind.name]
    if kind.name in structures:
        raise SystemExit(f"{kind.name} is passed by value: add its size to STRUCTURES")
    return 1


def stubs(name, definition, structures):
    names = [method.name for method in definition.methods]
    names = [f"{method}_{6 + index}" if names.index(method) != index else method for index, method in enumerate(names)]
    lines = ["enum {"] + [f"\t{name}_{method}_slot = {6 + index}," for index, method in enumerate(names)]
    lines += [f"\t{name}_methods = {6 + len(names)}", "};"]
    for index, method in enumerate(definition.methods):
        count = sum(words(kind, structures) for _, kind in method.parameters) + (str(method.returns) != "void")
        arguments = "".join(f", DWORD a{word}" for word in range(count))
        lines.append(f'static HRESULT STDMETHODCALLTYPE {name}_stub_{6 + index}(void *self{arguments}) {{ return unimplemented("{name}", "{names[index]}"); }}')
    lines.append(f"static void *{name}_table[{6 + len(names)}] = {{NULL, NULL, NULL, NULL, NULL, NULL,")
    lines += [f"\t(void *){name}_stub_{6 + index}," for index in range(len(names))] + ["};", ""]
    return lines


def identifier(guid):
    parts = guid.split("-")
    rest = parts[3] + parts[4]
    tail = ", ".join(f"0x{rest[index:index + 2]}" for index in range(0, 16, 2))
    return f"{{0x{parts[0]}, 0x{parts[1]}, 0x{parts[2]}, {{{tail}}}}}"


def render(windows, microsoft, structures):
    lines = ["/* SPDX-License-Identifier: MIT", " * Copyright (c) 2026 Mirko Brombin", " * See LICENSES/MIT.txt.", " */",
             "/* Generated by scripts/generate-composition-identities.py from Microsoft's metadata as windows-rs distributes it",
             f" * (revision {REVISION}, MIT); regenerate rather than edit.",
             " * Each Windows.UI.Composition interface beside the identifier of its Microsoft.UI.Composition twin, whose methods are the same. */",
             "",
             "struct identity {", "\tGUID microsoft, windows;", "};", "", "static const struct identity microsoft_identities[] = {"]
    for name in INTERFACES:
        twin, own = microsoft[f"Microsoft.UI.Composition.{name}"], windows[f"Windows.UI.Composition.{name}"]
        if shape(twin) != shape(own):
            raise SystemExit(f"Microsoft.UI.Composition.{name} differs from its Windows twin: it needs a table of its own")
        lines.append(f"\t{{{identifier(twin.guid)}, {identifier(own.guid)}}}, /* {name} */")
    lines += ["};", "", "/* Each interface's place above, for the ones the headers of the toolchain do not declare. */", "enum {"]
    lines += [f"\tidentity_{name}," for name in INTERFACES]
    lines += ["};", "", "/* The twins that lack one method of their Windows interface: its place in the table, counting IInspectable's six. */",
              "struct reshaped {", "\tGUID microsoft, windows;", "\tUINT dropped;", "};", "",
              "static const struct reshaped microsoft_reshaped[] = {"]
    for name in RESHAPED:
        twin, own = microsoft[f"Microsoft.UI.Composition.{name}"], windows[f"Windows.UI.Composition.{name}"]
        dropped = [index for index in range(len(own.methods)) if shape(own)[:index] + shape(own)[index + 1:] == shape(twin)]
        if len(dropped) != 1:
            raise SystemExit(f"Microsoft.UI.Composition.{name} is not its Windows twin less one method")
        lines.append(f"\t{{{identifier(twin.guid)}, {identifier(own.guid)}, {6 + dropped[0]}}}, /* {name} less {own.methods[dropped[0]].name} */")
    lines += ["};", "", "/* The stubbed interfaces' tables: the component fills IInspectable's six slots, and each method it writes. */"]
    for name in STUBBED:
        lines += stubs(name, windows[f"Windows.UI.Composition.{name}"], structures)
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--check", action="store_true", help="compare the committed header instead of writing it")
    parser.add_argument("--metadata", type=Path, help="a folder holding downloaded copies of the pinned Windows.winmd and Microsoft.UI.winmd")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        folder = args.metadata or Path(scratch)
        types, structures = {}, set()
        for (url, sha), prefix in ((WINDOWS, "Windows.UI.Composition."), (MICROSOFT, "Microsoft.UI.Composition.")):
            path = folder / url.rsplit("/", 1)[1]
            if not args.metadata:
                downloads.fetch(url, path, sha, "Windows metadata")
            every = list(winmd.Metadata(path).types())
            types[prefix] = {definition.full_name: definition for definition in every if definition.full_name.startswith(prefix)}
            structures |= {definition.full_name for definition in every if definition.extends == "System.ValueType"}
    text = render(types["Windows.UI.Composition."], types["Microsoft.UI.Composition."], structures)
    if args.check:
        if TARGET.read_text() != text:
            raise SystemExit(f"{TARGET.relative_to(ROOT)} differs from what the pinned metadata gives; run {Path(__file__).name}")
        print(f"{TARGET.relative_to(ROOT)} matches the pinned metadata")
        return
    TARGET.write_text(text)
    print(TARGET)


if __name__ == "__main__":
    main()
