---
title: "How Raven works"
description: "What happens between a Windows program and Linux: execution, the system services Raven provides, and where each part lives in the source."
applies: ["Raven contributors", "Curious users"]
---
Raven is not an emulator and not a virtual machine. A Windows program's own machine code runs directly on your CPU, inside a sandbox where it cannot reach Linux. Every call it makes to the system is answered by Raven, which plays the part of the Windows kernel and its services.

## The parts

| Part | What it does | Source |
| --- | --- | --- |
| Launcher | Parses the command line, prepares the prefix and starts the program | `native/main.cpp`, `native/launcher.cpp` |
| Execution | Runs the program's code on the CPU, 64-bit and 32-bit side by side | `native/cpu/`, `native/nt/` |
| NT layer | Processes, threads, memory, files, the registry, synchronisation | `native/nt/` |
| Loader | Reads executables and libraries, resolves their imports and side-by-side assemblies | `native/pe/`, `native/nt/` |
| System libraries | Raven's own Windows DLLs, built from its sources | `native/guest/` |
| Desktop | Windows, input and drawing on Wayland, or the experimental X11 desktop | `native/desktop/` |
| Graphics | Direct3D through Vulkan: DXVK for 8 to 11, vkd3d-proton for 12, presented on the desktop | `native/graphics/`, provisioned components |

## The sandbox

A program sees only the files it is given: its own folder, paths on its command line and what is chosen in its file dialogs. On kernels with Landlock, Raven also confines itself to the prefix, its own files, the system's libraries and devices, and the paths granted to the program.

## Programs and what they own

When an installer ends, what it made belongs to the program it installed. Each program writes what it owns in place for every program to see; what it changes anywhere else in the prefix goes to a layer only it sees. Documents, temporary folders and the registry keys Windows reads for every program stay shared.

> [!NOTE]
> The pages of this section go part by part through the source. Each one links to the files it describes, so you can read the code next to the explanation.
