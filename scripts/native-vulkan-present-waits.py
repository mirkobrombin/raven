#!/usr/bin/env python3
"""Run a Raven command with "waits" for the program when the host's Vulkan driver offers present waits.

testdata/native_cpu/hidden_present_client.c with "waits" fails when Raven's Vulkan bridge does not offer VK_KHR_present_wait. The
bridge offers it where the host driver does, which only the host can tell: the first device of the host's Vulkan loader, which the
program presents with, is asked here.

usage: native-vulkan-present-waits.py RAVEN [RAVEN ARGUMENTS...] PROGRAM
"""

import ctypes
import os
import sys


class InstanceInfo(ctypes.Structure):
    _fields_ = [("type", ctypes.c_uint32), ("next", ctypes.c_void_p), ("flags", ctypes.c_uint32), ("application", ctypes.c_void_p),
                ("layer_count", ctypes.c_uint32), ("layers", ctypes.c_void_p), ("extension_count", ctypes.c_uint32),
                ("extensions", ctypes.c_void_p)]


class Extension(ctypes.Structure):
    _fields_ = [("name", ctypes.c_char * 256), ("version", ctypes.c_uint32)]


def offers(name):
    try:
        vulkan = ctypes.CDLL("libvulkan.so.1")
    except OSError:
        return False
    instance = ctypes.c_void_p()
    # VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO
    if vulkan.vkCreateInstance(ctypes.byref(InstanceInfo(type=1)), None, ctypes.byref(instance)) != 0:
        return False
    try:
        count, device = ctypes.c_uint32(1), ctypes.c_void_p()
        if vulkan.vkEnumeratePhysicalDevices(instance, ctypes.byref(count), ctypes.byref(device)) < 0 or not count.value:
            return False
        count = ctypes.c_uint32(0)
        if vulkan.vkEnumerateDeviceExtensionProperties(device, None, ctypes.byref(count), None) != 0:
            return False
        extensions = (Extension * count.value)()
        if vulkan.vkEnumerateDeviceExtensionProperties(device, None, ctypes.byref(count), extensions) < 0:
            return False
        return any(extension.name == name for extension in extensions[:count.value])
    finally:
        vulkan.vkDestroyInstance(instance, None)


command = sys.argv[1:]
waits = offers(b"VK_KHR_present_wait")
print(f"the host's Vulkan driver offers present waits: {'yes' if waits else 'no'}", flush=True)
os.execv(command[0], command + (["--", "waits"] if waits else []))
