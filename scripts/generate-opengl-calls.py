#!/usr/bin/env python3
"""Writes native/graphics/opengl_calls.inc from the registry of OpenGL (gl.xml of KhronosGroup/OpenGL-Registry).

    python3 scripts/generate-opengl-calls.py gl.xml native/graphics/opengl_bridge.cpp > native/graphics/opengl_calls.inc

The bridge's own source names the calls it answers by hand. Every other call of OpenGL 4 and of the extensions listed here becomes a row that
says how much memory of the program each of its pointers names, or an alias of a call the bridge answers. An extension with a call that is
neither is one the program isn't told about."""

import re
import sys
import xml.etree.ElementTree as ElementTree

VENDORS = {"ARB", "EXT", "KHR", "ATI", "AMD", "APPLE", "MESA", "SGIS", "S3", "NV", "3DFX", "WIN", "GREMEDY"}

# Extensions about objects of the host's own system, which a Windows program has no use for.
FOREIGN = re.compile(r"_fd$|win32|vertex_array_range|pixel_data_range|NV_vertex_program|EGL|vdpau|semaphore|memory_object|sync_object|INTEL|vulkan|command_list|path_rendering|video|x11")

# Calls of the registry that opengl_bridge.cpp answers by hand, beside those of its own lists.
WRITTEN = {
    "glDrawArraysIndirect", "glDrawElementsIndirect", "glMultiDrawArraysIndirect", "glMultiDrawElementsIndirect", "glMultiDrawArraysIndirectCount",
    "glMultiDrawElementsIndirectCount", "glDrawArraysInstancedBaseInstance", "glDrawElementsInstancedBaseInstance",
    "glDrawElementsInstancedBaseVertexBaseInstance", "glCreateShaderProgramv", "glDebugMessageCallback", "glObjectPtrLabel",
    "glGetObjectPtrLabel", "glMapNamedBuffer", "glMapNamedBufferRange", "glUnmapNamedBuffer", "glFlushMappedNamedBufferRange",
    "glGetNamedBufferPointerv", "glGetNamedBufferParameteriv", "glGetNamedBufferParameteri64v", "glGetProgramStringARB",
}

# Aliases the registry doesn't tell of.
SAME = {"glDebugMessageCallbackARB": "glDebugMessageCallback"}

# Lengths the registry leaves out or gives in words.
LENGTHS = {
    ("glViewportArrayv", "v"): "count*4", ("glScissorArrayv", "v"): "count*4", ("glDepthRangeArrayv", "v"): "count*2",
    ("glDepthRangeArraydvNV", "v"): "count*2",
    ("glFramebufferSampleLocationsfvARB", "v"): "count*2", ("glNamedFramebufferSampleLocationsfvARB", "v"): "count*2",
    ("glFramebufferSampleLocationsfvNV", "v"): "count*2", ("glNamedFramebufferSampleLocationsfvNV", "v"): "count*2",
    ("glTextureSubImage1D", "pixels"): "COMPSIZE(format,type,width)", ("glTextureSubImage2D", "pixels"): "COMPSIZE(format,type,width,height)",
    ("glTextureSubImage3D", "pixels"): "COMPSIZE(format,type,width,height,depth)",
    ("glSpecializeShaderARB", "pConstantIndex"): "numSpecializationConstants",
    ("glSpecializeShaderARB", "pConstantValue"): "numSpecializationConstants",
    ("glSpecializeShader", "pConstantIndex"): "numSpecializationConstants",
    ("glSpecializeShader", "pConstantValue"): "numSpecializationConstants",
}

# Outputs whose room is told in bytes whatever their type.
ROOMS = {"glGetnMapdv", "glGetnMapfv", "glGetnMapiv", "glGetnPixelMapfv", "glGetnPixelMapuiv", "glGetnPixelMapusv"}

QUERIES = re.compile(r"NONE|COMPSIZE\((pname|param|target|target,pname|buffer|name|pname,.*|program,location|program,pname|value|mode|attrib)\)")


class Command:
    def __init__(self, node):
        proto = node.find("proto")
        self.name = proto.find("name").text
        self.result = "".join(proto.itertext()).strip()[:-len(self.name)].strip()
        self.types, self.names, self.lengths = [], [], []
        for param in node.findall("param"):
            name = param.find("name").text
            text = "".join(param.itertext()).strip()
            self.types.append(" ".join(text[:-len(name)].split()))
            self.names.append(name)
            self.lengths.append(re.sub(r"\s", "", param.get("len") or "NONE"))
        alias = node.find("alias")
        self.alias = SAME.get(self.name) or (alias.get("name") if alias is not None else None)

    def wide(self):
        """The arguments that take two words in a 32-bit program."""
        mask = 0
        for index, kind in enumerate(self.types):
            if kind in ("GLdouble", "GLclampd", "GLuint64", "GLint64", "GLuint64EXT", "GLint64EXT"):
                mask |= 1 << index
        return mask

    def passed(self):
        """What each pointer names, or None when a row can't say it."""
        rows = []
        if "*" in self.result or re.search(r"GLsync|_cl_|DEBUGPROC", self.result + " ".join(self.types)):
            return None
        for index, (kind, name, length) in enumerate(zip(self.types, self.names, self.lengths)):
            if "*" not in kind:
                continue
            if kind.count("*") > 1:
                return None
            length = LENGTHS.get((self.name, name), length)
            const = kind.startswith("const")
            unit = re.sub(r"const|\*|\s", "", kind)
            row = self.describe(index, unit, const, length)
            if row is None:
                return None
            rows.append(row)
        return rows

    def describe(self, index, unit, const, length):
        at = self.names.index
        if "Pointer" in self.name and not self.name.startswith("glGet") and unit in ("void", "GLboolean"):
            return f"{index}, Passed::address"
        if self.name in ROOMS:
            return f"{index}, Passed::bytes, {at('bufSize')}"
        if unit in ("GLintptr", "GLsizeiptr"):
            return f"{index}, Passed::words, {at(length)}" if length in self.names else None
        fixed = re.fullmatch(r"\d+", length)
        if fixed:
            return f"{index}, Passed::values, -1, {length}"
        counted = re.fullmatch(r"([A-Za-z]\w*)(?:([*/])(\d+))?", length)
        if counted and counted[1] in self.names:
            if unit == "void":
                image = re.search(r"Image|ReadnPixels", self.name)
                return f"{index}, Passed::{'image_bytes' if image else 'bytes'}, {at(counted[1])}"
            times = int(counted[3] or 1) * (-1 if counted[2] == "/" else 1)
            return f"{index}, Passed::values, {at(counted[1])}, {times}"
        inside = re.fullmatch(r"COMPSIZE\((.*)\)", length)
        if unit == "void":
            sides = inside[1].split(",") if inside else []
            if not const or sides[:2] != ["format", "type"] or not all(side in self.names for side in sides):
                return None
            places = [str(at(side)) if side in sides else "-1" for side in ("format", "type", "width", "height", "depth")]
            clears = self.name.startswith("glClear")
            return f"{index}, Passed::{'pixel' if clears else 'image'}, -1, 1, {{{', '.join(places)}}}"
        if unit in ("GLchar", "GLcharARB"):
            if not const:
                return None
            if inside and "length" in inside[1]:
                return f"{index}, Passed::label, {at('length')}"
            return f"{index}, Passed::text" if length in ("NONE", "COMPSIZE(name)") else None
        if QUERIES.fullmatch(length):
            return f"{index}, Passed::{'some' if const else 'query'}"
        return None


def drawn_by_hand(name):
    """Draws read the program's vertices, and mappings are kept by the bridge: neither is ever a plain row."""
    return re.match(r"gl(Multi)?(Draw(Arrays|Elements|RangeElements|Element)|Map|ModeDraw)|glUnmap|glArrayElement", name) is not None


def main():
    registry = ElementTree.parse(sys.argv[1]).getroot()
    source = open(sys.argv[2], encoding="utf-8").read()
    plain = set()
    for block in re.findall(r"#define RAVEN_GL_(?:SCALARS|VECTORS|UNIFORMS)\(X\)(.*?)\n\n", source, re.S):
        plain |= set(re.findall(r"X\((gl\w+)[,)]", block))
    answered = (plain | set(re.findall(r"X\((gl\w+)[,)]", source))) - WRITTEN
    commands = {command.name: command for command in map(Command, registry.find("commands"))}
    providers, extensions = {}, {}
    for feature in registry.findall("feature"):
        if feature.get("api") == "gl":
            for command in feature.iter("command"):
                providers.setdefault(command.get("name"), []).append(feature.get("name")[len("GL_VERSION_"):].replace("_", "."))
    for extension in registry.find("extensions"):
        if re.search(r"\bgl(core)?\b", extension.get("supported")):
            extensions[extension.get("name")] = list(dict.fromkeys(command.get("name") for command in extension.iter("command")))

    def way(name, seen=()):
        command = commands[name]
        if name in answered or name in WRITTEN:
            return "answered"
        # An alias of a call that a row or a plain call makes is a call of its own, which some drivers treat otherwise.
        if command.alias and command.alias not in seen and command.alias not in plain and not (
                command.alias not in answered | WRITTEN and command.passed() is not None):
            target = way(command.alias, (*seen, name))
            if target:
                return "alias"
        if not drawn_by_hand(name) and command.passed() is not None:
            return "row"
        return "alias" if command.alias in plain else None

    told, withheld = {}, []
    for name, listed in extensions.items():
        if not listed:
            continue
        missing = [command for command in listed if not way(command)]
        if name.split("_")[1] not in VENDORS or FOREIGN.search(name) or missing:
            withheld.append(name)
            print(f"{name}: {len(missing)} of {len(listed)}: {' '.join(missing)[:160]}", file=sys.stderr)
            continue
        for command in listed:
            told.setdefault(command, []).append(name[len("GL_"):])
    wanted = [name for name in {**providers, **told} if name not in answered]
    lost = [name for name in wanted if not way(name)]
    if lost:
        raise SystemExit("no way to call " + " ".join(lost))
    print("// Written by scripts/generate-opengl-calls.py from the registry of OpenGL.")
    for name in sorted(wanted):
        command = commands[name]
        by = " ".join([*providers.get(name, [])[:1], *told.get(name, [])])
        if name in WRITTEN:
            print(f'RAVEN_GL_WRITTEN({name}, "{by}")')
        elif way(name) == "alias":
            print(f'RAVEN_GL_ALIAS({name}, {command.alias}, "{by}")')
        else:
            lengths = "".join(f", {{{row}}}" for row in command.passed())
            kinds = ", ".join(command.types).replace(" *", "*")
            print(f'RAVEN_GL_ROW({name}, "{by}", {command.wide():#x}, {command.result}({kinds}){lengths})')
    for name in sorted(withheld):
        print(f"RAVEN_GL_WITHHELD({name})")


main()
