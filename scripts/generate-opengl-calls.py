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

