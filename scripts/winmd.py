"""Reads Windows Runtime metadata (.winmd), the ECMA-335 tables a PE file carries, for the generators that write Raven's projections.

Only what those generators ask for is decoded: types with their namespace, base, interfaces, methods, parameters, fields and generic
parameters, the custom attributes (the interface identifiers live in GuidAttribute), and method and field signatures. Rows are read
lazily from the table stream; nothing is cached beyond the decoded heaps' lookups."""

import struct
from dataclasses import dataclass, field
from pathlib import Path

# ECMA-335 II.22: the tables in stream order and their columns. A column is a fixed size in bytes, a heap ("s" strings, "g" GUIDs,
# "b" blobs), the index of one table ("t:Name") or a coded index ("c:Kind").
TABLES = (
    ("Module", ("2", "s", "g", "g", "g")),
    ("TypeRef", ("c:ResolutionScope", "s", "s")),
    ("TypeDef", ("4", "s", "s", "c:TypeDefOrRef", "t:Field", "t:MethodDef")),
    ("FieldPtr", ("t:Field",)),
    ("Field", ("2", "s", "b")),
    ("MethodPtr", ("t:MethodDef",)),
    ("MethodDef", ("4", "2", "2", "s", "b", "t:Param")),
    ("ParamPtr", ("t:Param",)),
    ("Param", ("2", "2", "s")),
    ("InterfaceImpl", ("t:TypeDef", "c:TypeDefOrRef")),
    ("MemberRef", ("c:MemberRefParent", "s", "b")),
    ("Constant", ("2", "c:HasConstant", "b")),
    ("CustomAttribute", ("c:HasCustomAttribute", "c:CustomAttributeType", "b")),
    ("FieldMarshal", ("c:HasFieldMarshal", "b")),
    ("DeclSecurity", ("2", "c:HasDeclSecurity", "b")),
    ("ClassLayout", ("2", "4", "t:TypeDef")),
    ("FieldLayout", ("4", "t:Field")),
    ("StandAloneSig", ("b",)),
    ("EventMap", ("t:TypeDef", "t:Event")),
    ("EventPtr", ("t:Event",)),
    ("Event", ("2", "s", "c:TypeDefOrRef")),
    ("PropertyMap", ("t:TypeDef", "t:Property")),
    ("PropertyPtr", ("t:Property",)),
    ("Property", ("2", "s", "b")),
    ("MethodSemantics", ("2", "t:MethodDef", "c:HasSemantics")),
    ("MethodImpl", ("t:TypeDef", "c:MethodDefOrRef", "c:MethodDefOrRef")),
    ("ModuleRef", ("s",)),
    ("TypeSpec", ("b",)),
    ("ImplMap", ("2", "c:MemberForwarded", "s", "t:ModuleRef")),
    ("FieldRVA", ("4", "t:Field")),
    ("EncLog", ("4", "4")),
    ("EncMap", ("4",)),
    ("Assembly", ("4", "2", "2", "2", "2", "4", "b", "s", "s")),
    ("AssemblyProcessor", ("4",)),
    ("AssemblyOS", ("4", "4", "4")),
    ("AssemblyRef", ("2", "2", "2", "2", "4", "b", "s", "s", "b")),
    ("AssemblyRefProcessor", ("4", "t:AssemblyRef")),
    ("AssemblyRefOS", ("4", "4", "4", "t:AssemblyRef")),
    ("File", ("4", "s", "b")),
    ("ExportedType", ("4", "4", "s", "s", "c:Implementation")),
    ("ManifestResource", ("4", "4", "s", "c:Implementation")),
    ("NestedClass", ("t:TypeDef", "t:TypeDef")),
    ("GenericParam", ("2", "2", "c:TypeOrMethodDef", "s")),
    ("MethodSpec", ("c:MethodDefOrRef", "b")),
    ("GenericParamConstraint", ("t:GenericParam", "c:TypeDefOrRef")),
)
NAMES = [name for name, _ in TABLES]
# ECMA-335 II.24.2.6: each coded index names its tables in tag order (None marks an unused tag).
CODED = {
    "TypeDefOrRef": ("TypeDef", "TypeRef", "TypeSpec"),
    "HasConstant": ("Field", "Param", "Property"),
    "HasCustomAttribute": ("MethodDef", "Field", "TypeRef", "TypeDef", "Param", "InterfaceImpl", "MemberRef", "Module", "DeclSecurity",
                           "Property", "Event", "StandAloneSig", "ModuleRef", "TypeSpec", "Assembly", "AssemblyRef", "File",
                           "ExportedType", "ManifestResource", "GenericParam", "GenericParamConstraint", "MethodSpec"),
    "HasFieldMarshal": ("Field", "Param"),
    "HasDeclSecurity": ("TypeDef", "MethodDef", "Assembly"),
    "MemberRefParent": ("TypeDef", "TypeRef", "ModuleRef", "MethodDef", "TypeSpec"),
    "HasSemantics": ("Event", "Property"),
    "MethodDefOrRef": ("MethodDef", "MemberRef"),
    "MemberForwarded": ("Field", "MethodDef"),
    "Implementation": ("File", "AssemblyRef", "ExportedType"),
    "CustomAttributeType": (None, None, "MethodDef", "MemberRef", None),
    "ResolutionScope": ("Module", "ModuleRef", "AssemblyRef", "TypeRef"),
    "TypeOrMethodDef": ("TypeDef", "MethodDef"),
}
# ECMA-335 II.23.1.16: the element types of signatures this metadata uses.
ELEMENTS = {0x01: "void", 0x02: "bool", 0x03: "char16", 0x04: "i8", 0x05: "u8", 0x06: "i16", 0x07: "u16", 0x08: "i32", 0x09: "u32",
            0x0a: "i64", 0x0b: "u64", 0x0c: "f32", 0x0d: "f64", 0x0e: "string", 0x18: "isize", 0x19: "usize", 0x1c: "object"}
INTERFACE = 0x20
SEMANTICS = {0x1: "setter", 0x2: "getter", 0x8: "adder", 0x10: "remover"}


@dataclass(frozen=True)
class Type:
    """A type as a signature names it: a primitive, a named type with generic arguments, a generic parameter, or an array of one."""
    kind: str
    name: str = ""
    arguments: tuple = ()
    element: object = None
    byref: bool = False

    def __str__(self):
        text = self.name
        if self.kind == "generic":
            text = f"{self.name}<{', '.join(str(argument) for argument in self.arguments)}>"
        elif self.kind == "array":
            text = f"{self.element}[]"
        return ("ref " if self.byref else "") + text


@dataclass
class Method:
    name: str
    flags: int
    returns: Type
    parameters: list = field(default_factory=list)
    semantics: str = ""


@dataclass
class TypeDefinition:
    namespace: str
    name: str
    flags: int
    extends: str
    guid: str = ""
    interfaces: list = field(default_factory=list)
    methods: list = field(default_factory=list)
    fields: list = field(default_factory=list)
    generics: list = field(default_factory=list)
    attributes: list = field(default_factory=list)

    @property
    def full_name(self):
        return f"{self.namespace}.{self.name}" if self.namespace else self.name

    @property
    def is_interface(self):
        return bool(self.flags & INTERFACE)


class _Reader:
    def __init__(self, data, offset=0):
        self.data = data
        self.offset = offset

    def take(self, size):
        value = int.from_bytes(self.data[self.offset:self.offset + size], "little")
        self.offset += size
        return value

    def compressed(self):
        # ECMA-335 II.23.2: one, two or four bytes, told apart by the first byte's top bits.
        first = self.data[self.offset]
        if first & 0x80 == 0:
            self.offset += 1
            return first
        if first & 0xc0 == 0x80:
            value = ((first & 0x3f) << 8) | self.data[self.offset + 1]
            self.offset += 2
            return value
        value = ((first & 0x1f) << 24) | (self.data[self.offset + 1] << 16) | (self.data[self.offset + 2] << 8) | self.data[self.offset + 3]
        self.offset += 4
        return value


