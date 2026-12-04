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


class Catalog:
    """Every type the metadata files define, by full name, and what the type system makes of them."""

    def __init__(self, paths):
        self.types = {}
        for path in paths:
            for definition in winmd.Metadata(path).types():
                self.types.setdefault(definition.full_name, definition)
        KNOWN.update(self.types)

    def kind(self, name):
        definition = self.types[name]
        if definition.is_interface:
            return "interface"
        return {"System.Enum": "enum", "System.ValueType": "struct", "System.MulticastDelegate": "delegate"}.get(definition.extends, "class")

    def signature(self, ty):
        if ty.kind == "primitive":
            return PRIMITIVES[ty.name]
        if ty.kind == "generic":
            definition = self.types[ty.name]
            return "pinterface({" + definition.guid + "};" + ";".join(self.signature(argument) for argument in ty.arguments) + ")"
        if ty.name == "System.Guid":
            return "g16"
        definition = self.types[ty.name]
        kind = self.kind(ty.name)
        if kind == "interface":
            return "{" + definition.guid + "}"
        if kind == "delegate":
            return "delegate({" + definition.guid + "})"
        if kind == "enum":
            flags = any(name == "System.FlagsAttribute" for name, _ in definition.attributes)
            return f"enum({ty.name};{'u4' if flags else 'i4'})"
        if kind == "struct":
            return f"struct({ty.name};" + ";".join(self.signature(field) for _, field, _ in definition.fields) + ")"
        return f"rc({ty.name};" + self.signature(parse(definition.default_interface)) + ")"

    def iid(self, ty):
        """The identifier of an interface or delegate, generic instances included."""
        if ty.kind == "generic":
            return iid_of(self.signature(ty))
        definition = self.types[ty.name]
        if self.kind(ty.name) == "class":
            default = parse(definition.default_interface)
            return self.iid(default) if default.kind == "generic" else self.types[default.name].guid
        return definition.guid


def substitute(ty, bindings):
    """A type with a generic definition's parameters replaced by an instance's arguments."""
    if ty.kind == "parameter":
        bound = bindings[ty.name]
        return winmd.Type(bound.kind, bound.name, bound.arguments, bound.element, ty.byref)
    if ty.kind == "generic":
        return winmd.Type("generic", ty.name, tuple(substitute(argument, bindings) for argument in ty.arguments), None, ty.byref)
    if ty.kind == "array":
        return winmd.Type("array", "", (), substitute(ty.element, bindings), ty.byref)
    return ty


def swapped(ty):
    """The type the other side names: Windows.UI.Xaml's types become Microsoft.UI.Xaml's, generic arguments included."""
    if ty.kind == "generic":
        return winmd.Type("generic", ty.name, tuple(swapped(argument) for argument in ty.arguments), None, ty.byref)
    if ty.kind == "array":
        return winmd.Type("array", "", (), swapped(ty.element), ty.byref)
    if ty.kind == "named":
        return winmd.Type("named", to_microsoft(ty.name), (), None, ty.byref)
    return ty


def to_windows(name):
    for windows, microsoft in SWAPPED:
        if name.startswith(microsoft + "."):
            twin = windows + name[len(microsoft):]
            return twin if twin in KNOWN else name
    return name


def mapped(name):
    return to_microsoft(name) != name


class Plan:
    """The faces the library needs: for each interface one side presents, which methods of the other side's interfaces serve it."""

    def __init__(self, catalog):
        self.catalog = catalog
        self.faces = {}
        self.generics = {}
        self.unmatched = {}

    def methods(self, ty):
        """An interface's or delegate's methods, with a generic instance's arguments in place of its parameters."""
        definition = self.catalog.types[ty.name]
        if ty.kind != "generic":
            return definition.methods if self.catalog.kind(ty.name) == "interface" else [m for m in definition.methods if m.name == "Invoke"]
        bindings = dict(zip(definition.generics, ty.arguments))
        methods = definition.methods if definition.is_interface else [m for m in definition.methods if m.name == "Invoke"]
        return [winmd.Method(m.name, m.flags, substitute(m.returns, bindings), [(n, substitute(k, bindings)) for n, k in m.parameters],
                             m.semantics) for m in methods]

    def crosses(self, ty):
        """Whether an object of this type is one side's and needs the other's interface: an interface, class or delegate of the
        swapped namespaces, or a generic instance with one among its arguments."""
        if ty.kind == "generic":
            return any(self.crosses(argument) or (argument.kind == "named" and mapped(argument.name)) for argument in ty.arguments)
        if ty.kind == "named" and ty.name in self.catalog.types and mapped(ty.name):
            return self.catalog.kind(ty.name) in ("interface", "class", "delegate")
        return False

    def note_generic(self, ty):
        bare = winmd.Type(ty.kind, ty.name, ty.arguments)
        if bare.kind == "generic" and self.crosses(bare) and str(bare) not in self.generics:
            self.generics[str(bare)] = bare
            for method in self.methods(bare):
                for used in [method.returns] + [k for _, k in method.parameters]:
                    self.note_generic(used.element if used.kind == "array" else used)


def version_less(name):
    """An interface's name without its version: WinUI 3 merged IUIElement2 to IUIElement10 into IUIElement."""
    return re.sub(r"\d+$", "", name)


class Face:
    """One interface presented over others: for each of its methods, the target interface and the slot that serves it, or None."""

    def __init__(self, presented, iid, delegate):
        self.presented, self.iid, self.delegate = presented, iid, delegate
        self.targets = []
        self.methods = []


def shape(method, swap):
    convert = swapped if swap else (lambda ty: ty)
    return (method.name, str(convert(method.returns)), tuple(str(convert(kind)) for _, kind in method.parameters))


def build(plan):
    """The faces of every interface and delegate of the swapped namespaces, both ways, and of the generic instances they use."""
    catalog = plan.catalog
    named = {}
    for name, definition in catalog.types.items():
        if definition.generics or not definition.guid or catalog.kind(name) not in ("interface", "delegate"):
            continue
        side = ("windows" if any(name.startswith(w + ".") for w, _ in SWAPPED) else
                "microsoft" if any(name.startswith(m + ".") for _, m in SWAPPED) else None)
        if side:
            named.setdefault((side, to_microsoft(version_less(name)) if side == "windows" else version_less(name)), []).append(name)
    for (side, base), names in named.items():
        others = named.get(("microsoft" if side == "windows" else "windows", base), [])
        for name in names:
            ty = winmd.Type("named", name)
            delegate = catalog.kind(name) == "delegate"
            face = Face(ty, catalog.iid(ty), delegate)
            # The witness: the twin of the interface without its version, which an object must have for the face to be made.
            witness = to_microsoft(version_less(name)) if side == "windows" else to_windows(name)
            if witness == name or witness not in catalog.types or catalog.kind(witness) != catalog.kind(name):
                plan.unmatched[name] = "no twin"
                continue
            face.targets.append(witness)
            offered = {}
            for other in others:
                for slot, method in enumerate(plan.methods(winmd.Type("named", other))):
                    offered.setdefault(shape(method, side == "microsoft"), (other, (3 if delegate else 6) + slot, method))
            for method in plan.methods(ty):
                found = offered.get(shape(method, side == "windows"))
                if found and found[0] not in face.targets:
                    face.targets.append(found[0])
                face.methods.append((method, found and (face.targets.index(found[0]), found[1], found[2])))
                for used in [method.returns] + [kind for _, kind in method.parameters]:
                    plan.note_generic(used.element if used.kind == "array" else used)
            plan.faces[name] = face
    for text, ty in list(plan.generics.items()):
        if not any(argument.kind == "named" and mapped(argument.name) or plan.crosses(argument) and "Windows.UI" in str(argument)
                   for argument in ty.arguments) or "Microsoft.UI" in text:
            continue
        twin = swapped(ty)
        try:
            catalog.iid(twin)
        except KeyError:
            plan.unmatched[text] = "no twin"
            continue
        for presented, target in ((ty, twin), (twin, ty)):
            delegate = catalog.kind(ty.name) == "delegate"
            face = Face(presented, catalog.iid(presented), delegate)
            face.targets = [target]
            for slot, (method, twin) in enumerate(zip(plan.methods(presented), plan.methods(target))):
                face.methods.append((method, (0, (3 if delegate else 6) + slot, twin)))
            plan.faces[str(presented)] = face


# Methods written by hand in native/guest/raven-xaml/manual.c, by the interface that presents them: those whose twin takes other
# arguments or does not do what UWP's does, and those with no twin that a UWP app calls.
MANUAL = {"Microsoft.UI.Xaml.IApplicationOverrides.OnLaunched": "manual_launched",
          "Windows.UI.Xaml.IWindowStatics.get_Current": "manual_window_current",
          "Windows.UI.Xaml.IApplication.add_Suspending": "manual_event_add", "Windows.UI.Xaml.IApplication.remove_Suspending": "manual_event_remove",
          "Windows.UI.Xaml.IApplication.add_Resuming": "manual_event_add", "Windows.UI.Xaml.IApplication.remove_Resuming": "manual_event_remove",
          "Windows.UI.Xaml.IApplication2.add_LeavingBackground": "manual_event_add",
          "Windows.UI.Xaml.IApplication2.remove_LeavingBackground": "manual_event_remove",
          "Windows.UI.Xaml.IApplication2.add_EnteredBackground": "manual_event_add",
          "Windows.UI.Xaml.IApplication2.remove_EnteredBackground": "manual_event_remove",
          "Windows.UI.Xaml.IApplication2.get_RequiresPointerMode": "manual_pointer_mode_get",
          "Windows.UI.Xaml.IApplication2.put_RequiresPointerMode": "manual_pointer_mode_put"}
C_PRIMITIVES = {"bool": "BYTE", "char16": "WCHAR", "u8": "BYTE", "i16": "INT16", "u16": "UINT16", "i32": "INT32", "u32": "UINT32",
                "i64": "INT64", "u64": "UINT64", "f32": "float", "f64": "double", "string": "HSTRING", "object": "void *"}


class Writer:
    """The C of the faces: one function per method of each face, its table, and the list of faces by identifier."""

    def __init__(self, plan):
        self.plan = plan
        self.catalog = plan.catalog
        self.iids = {}
        self.structures = {}
        self.lines = []

    def iid(self, text):
        if text not in self.iids:
            self.iids[text] = f"iid_{len(self.iids)}"
        return self.iids[text]

    def structure(self, name):
        if name not in self.structures:
            fields = [f"\t{self.value(kind)} f{index};" for index, (_, kind, _) in enumerate(self.catalog.types[name].fields)]
            self.structures[name] = (f"s_{len(self.structures)}", fields)
        return self.structures[name][0]

    def layout(self, ctype):
        """A C type with each structure written out as the shapes of its fields, so twins compare equal when their layouts are."""
        bare = ctype.rstrip(" *")
        if not bare.startswith("struct "):
            return ctype
        fields = next(fields for tag, fields in self.structures.values() if tag == bare[len("struct "):])
        inner = ",".join(self.layout(line.strip().rsplit(" ", 1)[0]) for line in fields)
        return "{" + inner + "}" + ctype[len(bare):]

    def value(self, ty):
        """The C type an argument of this type is passed as."""
        if ty.kind == "primitive":
            return C_PRIMITIVES[ty.name]
        if ty.kind != "named" or ty.name not in self.catalog.types:
            return "void *"
        if ty.name == "System.Guid":
            return "GUID"
        kind = self.catalog.kind(ty.name)
        if kind == "enum":
            return "UINT32" if any(name == "System.FlagsAttribute" for name, _ in self.catalog.types[ty.name].attributes) else "INT32"
        if kind == "struct":
            return "struct " + self.structure(ty.name)
        return "void *"

    def arguments(self, method):
        """Each argument as the ABI passes it: (C type, how it crosses, the type it is on its own side); an array is two arguments,
        and what the method gives back is a last argument it writes."""
        found = []
        for name, kind in method.parameters + ([("", winmd.Type(method.returns.kind, method.returns.name, method.returns.arguments,
                                                                 method.returns.element, True))] if str(method.returns) != "void" else []):
            if kind.kind == "array":
                element = self.value(kind.element)
                found += [("UINT32 *" if kind.byref else "UINT32", "pass", None),
                          (element + (" **" if kind.byref else " *"), "pass" if not self.plan.crosses(kind.element) else "array", None)]
            elif kind.byref:
                found.append((self.value(kind) + " *", "out" if self.plan.crosses(kind) else "pass", kind))
            elif name == "baseInterface" and str(kind) == "object":
                found.append(("void *", "outer", kind))
            else:
                found.append((self.value(kind), "in" if self.plan.crosses(kind) else "pass", kind))
        return found

    def thunk(self, name, face, method, found):
        presented = self.arguments(method)
        parameters = "".join(f", {ctype} a{index}" for index, (ctype, _, _) in enumerate(presented))
        head = f"static HRESULT STDMETHODCALLTYPE {name}(struct face *self{parameters})"
        if found and any(ctype != other and self.layout(ctype) != self.layout(other)
                         for (ctype, how, _), (other, _, _) in zip(presented, self.arguments(found[2])) if how == "pass"):
            found = None
        if not found or any(how == "array" for _, how, _ in presented):
            label = f"{face.presented}.{method.name}"
            return [head, "{", f'\treturn face_missing(self, "{label}");', "}", ""]
        target, slot, twin = found
        others = self.arguments(twin)
        body = [head, "{", f"\tvoid *target = self->targets[{target}];", "\tHRESULT hr;"]
        passed, after, releases = [], [], []
        for index, ((ctype, how, ty), (other_ctype, _, other)) in enumerate(zip(presented, others)):
            if how == "outer" or how == "in" and str(ty) != str(other):
                body.append(f"\tvoid *c{index} = NULL;")
                passed.append(f"c{index}")
                releases.append(f"c{index}")
            elif how == "out" and str(ty) != str(other):
                body.append(f"\tvoid *c{index} = NULL;")
                passed.append(f"&c{index}")
                after.append((index, ty))
            elif ctype != other_ctype and ctype.startswith("struct ") and not ctype.endswith("*"):
                # Twin structures have the same layout, checked above; only their C types differ.
                passed.append(f"*({other_ctype} *)&a{index}")
            elif ctype != other_ctype:
                passed.append(f"({other_ctype})a{index}")
            else:
                passed.append(f"a{index}")
        body.append("\tif (!target)")
        body.append(f'\t\treturn face_missing(self, "{face.presented}.{method.name}");')
        for index, ty in after:
            body += [f"\tif (!a{index})", "\t\treturn E_POINTER;"]
        for index, ((_, how, ty), (_, _, other)) in enumerate(zip(presented, others)):
            if how == "outer":
                body += [f"\tif (FAILED(hr = face_outer(a{index}, &c{index})))", "\t\treturn hr;"]
            elif how == "in" and str(ty) != str(other):
                body += [f"\tif (FAILED(hr = face_cross(a{index}, &{self.iid(self.catalog.iid(other))}, &c{index})))", "\t\treturn hr;"]
        types = "".join(f", {ctype}" for ctype, _, _ in others)
        body.append(f"\thr = ((HRESULT (STDMETHODCALLTYPE *)(void *{types}))(*(void ***)target)[{slot}])(target{''.join(', ' + p for p in passed)});")
        for held in releases:
            body.append(f"\tface_release({held});")
        for index, ty in after:
            body.append(f"\tif (SUCCEEDED(hr))")
            body.append(f"\t\thr = face_cross_out(c{index}, &{self.iid(self.catalog.iid(winmd.Type(ty.kind, ty.name, ty.arguments)))}, (void **)a{index});")
        body += ["\treturn hr;", "}", ""]
        return body

    def write(self):
        functions, tables, entries, declared = [], [], [], set()
        for number, (key, face) in enumerate(sorted(self.plan.faces.items())):
            names = []
            for index, (method, found) in enumerate(face.methods):
                manual = MANUAL.get(f"{face.presented}.{method.name}")
                if manual:
                    names.append(manual)
                    parameters = "".join(f", {ctype}" for ctype, _, _ in self.arguments(method))
                    declared.add(f"HRESULT STDMETHODCALLTYPE {manual}(struct face *self{parameters});")
                    continue
                names.append(f"f{number}_{index}")
                functions += self.thunk(names[-1], face, method, found)
            base = "FACE_DELEGATE" if face.delegate else "FACE_INSPECTABLE"
            tables.append(f"static const void *const table_{number}[] = {{{base}" + "".join(f", (const void *){n}" for n in names) + "};")
            targets = ", ".join("&" + self.iid(self.catalog.iid(t if not isinstance(t, str) else winmd.Type("named", t))) for t in face.targets)
            tables.append(f"static const GUID *const targets_{number}[] = {{{targets}}};")
            outer_first = int("Overrides" in str(face.presented) and not mapped_presented(face))
            entries.append((guid_bytes(face.iid), f"\t{{&{self.iid(face.iid)}, table_{number}, {len(face.targets)}, targets_{number}, "
                                                  f"{int(mapped_presented(face))}, {outer_first}}}, /* {key} */"))
        lines = ["/* Generated by scripts/generate-uwp-xaml.py; regenerate rather than edit. */", "", '#include "face.h"', ""]
        for name, (tag, fields) in self.structures.items():
            lines += [f"struct {tag} {{ /* {name} */"] + fields + ["};"]
        for text, symbol in self.iids.items():
            lines.append(f"static const GUID {symbol} = {c_guid(text)};")
        lines += sorted(declared)
        lines += [""] + functions + tables + ["", f"const struct face_kind face_kinds[{len(entries)}] = {{"]
        lines += [line for _, line in sorted(entries)] + ["};", f"const unsigned face_kind_count = {len(entries)};", ""]
        return "\n".join(lines)


def mapped_presented(face):
    """Whether the face presents a Windows interface: only those may a microsoft-ui-xaml object ask for."""
    return "Windows.UI" in str(face.presented) and "Microsoft.UI" not in str(face.presented)


def guid_bytes(text):
    import uuid
    return uuid.UUID(text).bytes_le


def c_guid(text):
    parts = text.split("-")
    rest = parts[3] + parts[4]
    return "{0x" + parts[0] + ", 0x" + parts[1] + ", 0x" + parts[2] + ", {" + ", ".join("0x" + rest[i:i + 2] for i in range(0, 16, 2)) + "}}"


def classes(catalog):
    """The runtime classes of Windows.UI.Xaml that microsoft-ui-xaml has under its own name, which the library serves."""
    return sorted(name for name, definition in catalog.types.items()
                  if any(name.startswith(windows + ".") for windows, _ in SWAPPED[:1]) and not definition.generics
                  and catalog.kind(name) == "class" and definition.default_interface and to_microsoft(name) != name
                  and catalog.kind(to_microsoft(name)) == "class")


def check(catalog):
    """The identifiers of generic instances the toolchain's headers also give."""
    string, inspectable = winmd.Type("primitive", "string"), winmd.Type("primitive", "object")
    queue = winmd.Type("named", "Windows.System.DispatcherQueue")
    known = {winmd.Type("generic", "Windows.Foundation.Collections.IIterable`1", (string,)): "e2fcc7c1-3bfc-5a0b-b2b0-72e769d1cb7e",
             winmd.Type("generic", "Windows.Foundation.TypedEventHandler`2", (queue, inspectable)): "fe79f855-2f40-5b88-a0c3-4c042a05dd05",
             winmd.Type("generic", "Windows.Foundation.TypedEventHandler`2",
                        (queue, winmd.Type("named", "Windows.System.DispatcherQueueShutdownStartingEventArgs"))):
             "b58b5e24-e1c6-528e-9d99-07ec8829dea5"}
    for ty, expected in known.items():
        found = catalog.iid(ty)
        if found != expected:
            raise SystemExit(f"{ty} has identifier {found}, not {expected}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--windows", type=Path, required=True, help="Windows.winmd")
    parser.add_argument("--microsoft", type=Path, nargs="+", required=True, help="Microsoft.UI.Xaml.winmd and the metadata it refers to")
    parser.add_argument("--output", type=Path, help="the folder the sources go to")
    args = parser.parse_args()
    catalog = Catalog([args.windows, *args.microsoft])
    check(catalog)
    plan = Plan(catalog)
    build(plan)
    total = sum(len(face.methods) for face in plan.faces.values())
    served = sum(1 for face in plan.faces.values() for _, found in face.methods if found)
    print(f"{len(plan.faces)} faces, {served} of {total} methods served, {len(plan.generics)} generic instances")
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        (args.output / "faces.c").write_text(Writer(plan).write())
        (args.output / "Windows.UI.Xaml.dll.classes").write_text("".join(f"{name}\n" for name in classes(catalog)))


if __name__ == "__main__":
    main()
