#!/usr/bin/env python3
"""Writes the interfaces of a page's objects from the tool chain's own headers.

Usage: make_faces.py INCLUDE_DIRECTORY OUTPUT_DIRECTORY SOURCE...

The sources name the interfaces their classes have as face_INTERFACE. Each becomes a table of functions that do nothing but hand a call
to object.c, as a member and its values, and a list of its members with the numbers scripts and programs call them by. The numbers of the
events come from there too."""
import re
import sys
from pathlib import Path

VALUES = {"BSTR": "VT_BSTR", "LONG": "VT_I4", "long": "VT_I4", "ULONG": "VT_UI4", "short": "VT_I2", "SHORT": "VT_I2", "USHORT": "VT_UI2",
          "VARIANT_BOOL": "VT_BOOL", "float": "VT_R4", "FLOAT": "VT_R4", "double": "VT_R8", "DOUBLE": "VT_R8", "DATE": "VT_DATE", "VARIANT": "VT_VARIANT",
          "BYTE": "VT_UI1", "ULONGLONG": "VT_UI8", "DWORD": "VT_UI4", "INT": "VT_I4", "int": "VT_I4"}
FIELDS = {"VT_BSTR": "bstrVal", "VT_I4": "lVal", "VT_UI4": "ulVal", "VT_I2": "iVal", "VT_UI2": "uiVal", "VT_BOOL": "boolVal", "VT_R4": "fltVal",
          "VT_R8": "dblVal", "VT_DATE": "date", "VT_UI1": "bVal", "VT_UI8": "ullVal"}


def tables(text):
    """The functions of every interface in order, each a name and its parameters after the object, as types and names."""
    found = {}
    for match in re.finditer(r"typedef struct (\w+)Vtbl \{(.*?)\n\s*END_INTERFACE", text, re.S):
        methods = []
        for returned, name, parameters in re.findall(r"^\s*([\w ]+?) \(STDMETHODCALLTYPE \*(\w+)\)\(\s*(.*?)\);", match.group(2), re.S | re.M):
            pieces = [" ".join(piece.split()) for piece in parameters.split(",")][1:]
            values = []
            for piece in pieces:
                kind, stars, own = re.fullmatch(r"(.*?)\s*(\**)\s*(\w+)", piece).groups()
                values.append((kind.strip(), len(stars), own))
            methods.append((returned.strip(), name, values))
        found[match.group(1)] = methods
    return found


class writer:
    def __init__(self, numbers, enumerations):
        self.numbers = numbers
        self.enumerations = enumerations
        self.members = {}
        self.out = []

    def member(self, name):
        return self.members.setdefault(name.lower(), name)

    def value(self, kind):
        if kind in VALUES:
            return VALUES[kind]
        return "VT_I4" if kind in self.enumerations else None

    def argument(self, index, kind, stars, own):
        kind = kind.replace("const ", "")
        if not stars:
            type_name = self.value(kind)
            if type_name == "VT_VARIANT":
                return f"values[{index}] = {own};"
            if type_name:
                return f"values[{index}].vt = {type_name}; values[{index}].{FIELDS[type_name]} = {own};"
        elif kind == "VARIANT" and stars == 1:
            return f"if ({own}) values[{index}] = *{own}; else values[{index}].vt = VT_ERROR;"
        elif kind == "SAFEARRAY":
            return f"values[{index}].vt = VT_ARRAY | VT_VARIANT; values[{index}].parray = {own};"
        elif stars == 1 and kind not in VALUES and kind not in self.enumerations:
            return f"values[{index}].vt = {own} ? VT_UNKNOWN : VT_NULL; values[{index}].punkVal = (IUnknown *){own};"
        return f"values[{index}].vt = VT_BYREF; values[{index}].byref = (void *){own};"

    def result(self, kind, stars):
        """How the last parameter takes the answer, or None when it takes none."""
        if stars == 1 and self.value(kind):
            return self.value(kind), "NULL"
        if stars == 2 and kind not in VALUES and kind != "void":
            return "VT_UNKNOWN", f"&IID_{kind}"
        return None

    def interface(self, name, methods):
        names, numbered = [], []
        dispatch = [method[1] for method in methods[3:7]] == ["GetTypeInfoCount", "GetTypeInfo", "GetIDsOfNames", "Invoke"]
        upper = name.upper()
        for returned, method, values in methods[7 if dispatch else 3:]:
            prefix, plain = (method[:4], method[4:]) if method[:4] in ("get_", "put_") else ("", method)
            if method.startswith("putref_"):
                prefix, plain = "put_", method[7:]
            # A name the C headers changed for the compiler's sake, such as IE8_length, keeps its number under the longer one.
            simple = re.sub(r"^(ie\d+|svg)_", "", plain)
            index = self.member(simple)
            number = f"DISPID_{upper}_{plain.upper()}"
            flag = {"get_": "FACE_GET", "put_": "FACE_PUT"}.get(prefix, "FACE_CALL")
            if dispatch and number in self.numbers:
                numbered.append((number, index, flag))
            parameters = ", ".join([f"{name} *face"] + [f"{kind} {'*' * stars}{own}" for kind, stars, own in values])
            tag = f"MEMBER_{index}"
            body = None
            if prefix == "get_" and len(values) == 1 and self.result(*values[0][:2]):
                type_name, iid = self.result(*values[0][:2])
                body = f"return face_get(face, {tag}, {type_name}, {iid}, {values[0][2]});"
            else:
                given, answer = list(values), None
                if given and prefix != "put_" and self.result(*given[-1][:2]):
                    answer = (*self.result(*given[-1][:2]), given[-1][2])
                    given.pop()
                lines = [self.argument(place, *value) for place, value in enumerate(given)]
                body = f"VARIANT values[{max(len(given), 1)}]; ZeroMemory(values, sizeof values); "
                body += " ".join(lines) + (" " if lines else "")
                if prefix == "put_":
                    body += f"return face_put(face, {tag}, values);"
                else:
                    type_name, iid, own = answer or ("VT_EMPTY", "NULL", "NULL")
                    body += f"return face_call(face, {tag}, values, {len(given)}, {type_name}, {iid}, {own});"
            if returned != "HRESULT":
                body = "return 0;" if returned != "void" else ""
            self.out.append(f"static {returned} WINAPI {name}_{method}_own({parameters}) {{ {body} }}")
            names.append(f"{name}_{method}_own")
        head = [f"(void *)face_{part}" for part in ("QueryInterface", "AddRef", "Release")]
        if dispatch:
            head += [f"(void *)face_{part}" for part in ("GetTypeInfoCount", "GetTypeInfo", "GetIDsOfNames", "Invoke")]
        self.out.append(f"static const void *const {name}_methods[] = {{{', '.join(head + ['(void *)' + own for own in names])}}};")
        rows = ", ".join(f"{{{number}, MEMBER_{index}, {flag}}}" for number, index, flag in numbered)
        self.out.append(f"static const face_member {name}_members[] = {{{rows or '{0, 0, 0}'}}};")
        self.out.append(f"const face face_{name} = {{&IID_{name}, {name}_methods, {name}_members, {len(numbered)}}};")


def main():
    include, output = Path(sys.argv[1]), Path(sys.argv[2])
    wanted = []
    listed = []
    for source in sys.argv[3:]:
        text = Path(source).read_text()
        wanted += re.findall(r"\bface_(I[A-Z]\w+)", text)
        # Members the classes have under names no interface here lists still need a place in the table of names.
        listed += re.findall(r'^\t*\{L"(\w+)"', text, re.M)
    header = (include / "mshtml.h").read_text()
    numbers = set(re.findall(r"#define (DISPID_\w+)", (include / "mshtmdid.h").read_text()))
    found = tables(header)
    made = writer(numbers, set(re.findall(r"typedef enum _?(\w+)", header)) | set(re.findall(r"^\} (\w+);", header, re.M)))
    for name in dict.fromkeys(wanted):
        if name in found:
            made.interface(name, found[name])
    for name in listed:
        made.member(name)
    order = sorted(made.members)
    lines = ["/* Written by make_faces.py. */", "#ifndef RAVEN_MSHTML_MEMBERS_H", "#define RAVEN_MSHTML_MEMBERS_H", "enum {"]
    lines += [f"\tMEMBER_{made.members[name]}," for name in order]
    lines += ["\tMEMBER_COUNT", "};", "#endif", ""]
    faces = [f"extern const face face_{name};" for name in dict.fromkeys(wanted) if name in found]
    (output / "faces.h").write_text("\n".join(["/* Written by make_faces.py. */", *faces, ""]))
    (output / "members.h").write_text("\n".join(lines))
    body = ["/* Written by make_faces.py. */", '#include "page.h"', "", "const WCHAR *const member_names[] = {"]
    body += [f'\tL"{made.members[name]}",' for name in order] + ["};", ""] + made.out
    # What programs that listen know each event by.
    listed = re.findall(r"#define (DISPID_EVMETH_ON\w+)\s+(\S+)", (include / "mshtmdid.h").read_text())
    # A few stand for numbers no header gives.
    events = sorted(name for name, number in listed if not number.startswith("EVENTID_"))
    body += ["const event_number event_numbers[] = {"] + [f'\t{{L"{name[16:].lower()}", {name}}},' for name in events] + ["\t{0}};", ""]
    (output / "faces.c").write_text("\n".join(body))


if __name__ == "__main__":
    main()
