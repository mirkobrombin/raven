---
title: "How Raven works"
description: "What happens between a Windows program and Linux: how its code runs, how its calls are answered, how its threads wait, and how the sandbox keeps it in its place."
applies: ["Raven contributors", "Curious users"]
---
Raven is not an emulator and not a virtual machine. A Windows program's machine code runs directly on your processor, in a Linux process of its own where it cannot reach Linux. Every request it makes to the system is answered by Raven, which plays the part of the Windows kernel and its system libraries.

## In this section

| Page | What it explains |
| --- | --- |
| [Execution](/docs/how-it-works/execution/) | The two processes behind every program, the agent that hands its stops to the runtime, and how 32-bit programs run |
| [How calls are answered](/docs/how-it-works/system-calls/) | The libraries a program gets, the three paths a call takes to its answer, and what a missing function does |
| [Threads and waits](/docs/how-it-works/threads-and-waits/) | Parallel threads, the turn and what is served beside it, and waits on `/dev/ntsync` checked against a TLA+ specification |
| [Sandbox and layers](/docs/how-it-works/sandbox-and-layers/) | What a program sees of your files, the Landlock confinement under it, and what each program owns in a shared prefix |
| [Loading programs and libraries](/docs/how-it-works/loader/) | The PE reader, the library search order, API sets, side-by-side assemblies and .NET programs |
| [Windows, input and drawing](/docs/how-it-works/desktop/) | The window manager inside Raven, frames, GDI, visual styles, input, and windows shared between processes |
| [Graphics](/docs/how-it-works/graphics/) | DXVK and vkd3d-proton, the Vulkan bridge, presentation, OpenGL, Direct2D and the HLSL compiler |
| [Files and the registry](/docs/how-it-works/files-and-registry/) | Drives, case, layers on the file system, pipes, and one registry shared by every process |
| [Audio](/docs/how-it-works/audio/) | One stream engine on your sound server, and WinMM, DirectSound, WASAPI and XAudio2 on top of it |

## The parts

| Part | What it does | Source |
| --- | --- | --- |
| Launcher | Parses the command line, prepares the prefix and starts the program | `native/main.cpp`, `native/launcher.cpp` |
| Execution | Runs the program's code on the processor, 64-bit and 32-bit side by side | `native/cpu/` |
| NT layer | Processes, threads, memory, files, the registry, synchronisation, the sandbox | `native/nt/` |
| Waits | Events, mutexes, semaphores and waits, on `/dev/ntsync` or Raven's own table | `native/waits/`, `native/model/` |
| Loader | Reads executables and libraries, resolves their imports and side-by-side assemblies | `native/pe/`, `native/peparse/`, `native/nt/` |
| System libraries | Raven's own Windows DLLs, built from its sources | `native/guest/` |
| Desktop | Windows, input and drawing on Wayland, or the experimental X11 desktop | `native/desktop/` |
| Graphics | Direct3D through Vulkan: DXVK for 8 to 11, vkd3d-proton for 12; OpenGL; presentation on the desktop | `native/graphics/`, `native/shader/` |

> [!NOTE]
> Each page of this section links to the files it describes, so you can read the code next to the explanation.
