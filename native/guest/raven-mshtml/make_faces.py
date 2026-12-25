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
