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
    default_interface: str = ""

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


class Metadata:
    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        root = self._metadata_root()
        self.streams = self._streams(root)
        self._tables()

    def _metadata_root(self):
        data = self.data
        pe = struct.unpack_from("<I", data, 0x3c)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError(f"{self.path} is not a PE file")
        sections = struct.unpack_from("<H", data, pe + 6)[0]
        optional = struct.unpack_from("<H", data, pe + 20)[0]
        magic = struct.unpack_from("<H", data, pe + 24)[0]
        directories = pe + 24 + (96 if magic == 0x10b else 112)
        cli = struct.unpack_from("<I", data, directories + 14 * 8)[0]
        self._sections = [struct.unpack_from("<IIII", data, pe + 24 + optional + index * 40 + 8)
                          for index in range(sections)]
        header = self._offset(cli)
        return self._offset(struct.unpack_from("<I", data, header + 8)[0])

    def _offset(self, rva):
        for size, address, _, raw in self._sections:
            if address <= rva < address + max(size, 1):
                return rva - address + raw
        raise ValueError(f"address {rva:#x} lies in no section of {self.path}")

    def _streams(self, root):
        length = struct.unpack_from("<I", self.data, root + 12)[0]
        position = root + 16 + length + 2
        count = struct.unpack_from("<H", self.data, position)[0]
        position += 2
        streams = {}
        for _ in range(count):
            offset, size = struct.unpack_from("<II", self.data, position)
            end = self.data.index(b"\0", position + 8)
            name = self.data[position + 8:end].decode()
            streams[name] = (root + offset, size)
            position += 8 + (end - position - 8 + 4) // 4 * 4
        return streams

    def _tables(self):
        start, _ = self.streams.get("#~") or self.streams["#-"]
        reader = _Reader(self.data, start + 6)
        sizes = reader.take(1)
        reader.take(1)
        present = reader.take(8)
        reader.take(8)
        self.counts = {name: (reader.take(4) if present >> index & 1 else 0) for index, name in enumerate(NAMES)}
        heap = {"s": 4 if sizes & 1 else 2, "g": 4 if sizes & 2 else 2, "b": 4 if sizes & 4 else 2}

        def width(column):
            if column.isdigit():
                return int(column)
            if column in heap:
                return heap[column]
            kind, target = column.split(":")
            if kind == "t":
                return 2 if self.counts[target] < 1 << 16 else 4
            tables = CODED[target]
            bits = (len(tables) - 1).bit_length()
            return 2 if max(self.counts.get(name, 0) for name in tables if name) < 1 << (16 - bits) else 4

        self.layout = {}
        position = reader.offset
        for name, columns in TABLES:
            widths = [width(column) for column in columns]
            self.layout[name] = (position, sum(widths), widths, columns)
            position += sum(widths) * self.counts[name]

    def row(self, table, index):
        """The columns of row index (1-based) of table, with coded indexes as (table, row)."""
        position, size, widths, columns = self.layout[table]
        reader = _Reader(self.data, position + (index - 1) * size)
        values = []
        for column, width in zip(columns, widths):
            value = reader.take(width)
            if column.startswith("c:"):
                tables = CODED[column[2:]]
                bits = (len(tables) - 1).bit_length()
                value = (tables[value & ((1 << bits) - 1)], value >> bits)
            values.append(value)
        return values

    def rows(self, table):
        return (self.row(table, index) for index in range(1, self.counts[table] + 1))

    def string(self, offset):
        start, _ = self.streams["#Strings"]
        end = self.data.index(b"\0", start + offset)
        return self.data[start + offset:end].decode()

    def blob(self, offset):
        start, _ = self.streams["#Blob"]
        reader = _Reader(self.data, start + offset)
        length = reader.compressed()
        return self.data[reader.offset:reader.offset + length]

    def guid(self, index):
        start, _ = self.streams["#GUID"]
        return self.data[start + (index - 1) * 16:start + index * 16]

    def type_name(self, table, index):
        """The full name of a TypeDef or TypeRef, with its generic arguments for a TypeSpec."""
        if table == "TypeDef":
            _, name, namespace, *_ = self.row("TypeDef", index)
        elif table == "TypeRef":
            _, name, namespace = self.row("TypeRef", index)
        elif table == "TypeSpec":
            return str(self._type(_Reader(self.blob(self.row("TypeSpec", index)[0]))))
        else:
            return ""
        namespace, name = self.string(namespace), self.string(name)
        return f"{namespace}.{name}" if namespace else name

    def _type(self, reader, generics=()):
        element = reader.take(1)
        if element == 0x10:
            return Type(**{**self._type(reader, generics).__dict__, "byref": True})
        if element in ELEMENTS:
            return Type("primitive", ELEMENTS[element])
        if element in (0x11, 0x12):
            coded = reader.compressed()
            table = ("TypeDef", "TypeRef", "TypeSpec")[coded & 3]
            return Type("named", self.type_name(table, coded >> 2))
        if element == 0x15:
            base = self._type(reader, generics)
            arguments = tuple(self._type(reader, generics) for _ in range(reader.compressed()))
            return Type("generic", base.name, arguments)
        if element == 0x13:
            number = reader.compressed()
            return Type("parameter", generics[number] if number < len(generics) else f"T{number}")
        if element == 0x1d:
            return Type("array", element=self._type(reader, generics))
        if element == 0x1f or element == 0x20:
            reader.compressed()
            return self._type(reader, generics)
        raise ValueError(f"unsupported element type {element:#x} in {self.path}")

    def method_signature(self, blob, generics=()):
        reader = _Reader(blob)
        convention = reader.take(1)
        if convention & 0x10:
            reader.compressed()
        count = reader.compressed()
        returns = self._type(reader, generics)
        return returns, [self._type(reader, generics) for _ in range(count)]

    def field_signature(self, blob, generics=()):
        reader = _Reader(blob)
        if reader.take(1) != 0x06:
            raise ValueError("not a field signature")
        return self._type(reader, generics)

    def _range(self, table, column, index):
        start = self.row("TypeDef", index)[column]
        end = self.row("TypeDef", index + 1)[column] if index < self.counts["TypeDef"] else self.counts[table] + 1
        return range(start, end)

    def types(self):
        """Every TypeDef but the module's own, with its members decoded."""
        interfaces, attributes, generics, semantics, defaults = {}, {}, {}, {}, {}
        implemented = list(self.rows("InterfaceImpl"))
        for owner, (table, index) in implemented:
            interfaces.setdefault(owner, []).append(self.type_name(table, index))
        for (table, index), (kind, constructor), value in self.rows("CustomAttribute"):
            if table == "TypeDef":
                attributes.setdefault(index, []).append((self._attribute_name(kind, constructor), self.blob(value)))
            elif table == "InterfaceImpl" and self._attribute_name(kind, constructor) == "Windows.Foundation.Metadata.DefaultAttribute":
                owner, (implemented_table, implemented_index) = implemented[index - 1]
                defaults[owner] = self.type_name(implemented_table, implemented_index)
        for _, _, (table, index), name in self.rows("GenericParam"):
            if table == "TypeDef":
                generics.setdefault(index, []).append(self.string(name))
        for flags, method, _ in self.rows("MethodSemantics"):
            semantics[method] = SEMANTICS.get(flags, "")
        for index in range(2, self.counts["TypeDef"] + 1):
            flags, name, namespace, (table, base), _, _ = self.row("TypeDef", index)
            definition = TypeDefinition(self.string(namespace), self.string(name), flags, self.type_name(table, base) if base else "")
            definition.interfaces = interfaces.get(index, [])
            definition.generics = generics.get(index, [])
            definition.attributes = attributes.get(index, [])
            definition.default_interface = defaults.get(index, "")
            for attribute, value in definition.attributes:
                if attribute == "Windows.Foundation.Metadata.GuidAttribute" and len(value) >= 18:
                    definition.guid = _guid(value[2:18])
            for method in self._range("MethodDef", 5, index):
                _, _, method_flags, method_name, signature, _ = self.row("MethodDef", method)
                returns, parameters = self.method_signature(self.blob(signature), definition.generics)
                names = self._parameter_names(method)
                definition.methods.append(Method(self.string(method_name), method_flags, returns,
                                                 list(zip(names + [""] * (len(parameters) - len(names)), parameters)),
                                                 semantics.get(method, "")))
            for entry in self._range("Field", 4, index):
                _, field_name, signature = self.row("Field", entry)
                definition.fields.append((self.string(field_name), self.field_signature(self.blob(signature), definition.generics),
                                          self._constant("Field", entry)))
            yield definition

    def _parameter_names(self, method):
        start = self.row("MethodDef", method)[5]
        end = self.row("MethodDef", method + 1)[5] if method < self.counts["MethodDef"] else self.counts["Param"] + 1
        names = []
        for index in range(start, end):
            _, sequence, name = self.row("Param", index)
            if sequence:
                names.append(self.string(name))
        return names

    def _constant(self, table, index):
        if not hasattr(self, "_constants"):
            # The first column holds the element type in its low byte and a padding byte.
            self._constants = {parent: (kind & 0xff, value) for kind, parent, value in self.rows("Constant")}
        found = self._constants.get((table, index))
        if not found:
            return None
        kind, value = found
        data = self.blob(value)
        size = {0x02: 1, 0x04: 1, 0x05: 1, 0x06: 2, 0x07: 2, 0x08: 4, 0x09: 4, 0x0a: 8, 0x0b: 8}.get(kind)
        return int.from_bytes(data[:size], "little", signed=kind in (0x04, 0x06, 0x08, 0x0a)) if size else data

    def _attribute_name(self, table, index):
        if table == "MemberRef":
            parent, _, _ = self.row("MemberRef", index)
            return self.type_name(*parent)
        if table == "MethodDef":
            for owner in range(1, self.counts["TypeDef"] + 1):
                if index in self._range("MethodDef", 5, owner):
                    return self.type_name("TypeDef", owner)
        return ""


def _guid(data):
    first, second, third = struct.unpack_from("<IHH", data)
    rest = data[8:16].hex()
    return f"{first:08x}-{second:04x}-{third:04x}-{rest[:4]}-{rest[4:]}"
