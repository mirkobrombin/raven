---
title: "Graphics"
order: 7
description: "How Direct3D, Vulkan, OpenGL, Direct2D and shader compilation reach your graphics card: DXVK and vkd3d-proton inside the program, the Vulkan bridge to the host driver, and presentation on the desktop."
covers: ["native/graphics", "native/shader", "scripts/provision-graphics.py"]
---
Windows graphics APIs all end at a graphics driver. In Raven they end at the Vulkan driver of your Linux system, through translation libraries that run inside the program and a bridge that carries their Vulkan calls to the driver.

## Direct3D

Direct3D runs inside the program, as Windows libraries:

| API | Library | Translates to |
| --- | --- | --- |
| Direct3D 8, 9, 10 and 11 | DXVK | Vulkan |
| Direct3D 12 | vkd3d-proton | Vulkan |

Both are open-source projects. Raven uses their official release builds at the versions pinned in `native/graphics/backends.json`, each checked against its SHA-256, and ships their sources and license notices with them. Raven's own `d3d11.dll` and `dxgi.dll` serve the creation functions and pass every other call to the library chosen, so the program gets the Direct3D it asked for. `RAVEN_D3D_DIRECTORY` points to other builds, for testing a newer DXVK or vkd3d-proton.

DXVK's `d3d9.dll` and `d3d11.dll` are the exception: `scripts/provision-graphics.py` builds them from the source of the same version with the patches in `native/graphics/patches/dxvk`. DXVK draws each finished frame into the window with a shader. On a computer without a graphics card that Vulkan can use, the processor does that drawing, and it can cost as much as the scene itself. There the patched libraries copy the frame when the result would be the same. With a graphics card they work as DXVK's own do.

Where the processor draws, a 64-bit program on Wayland that does not wait for the display has its frames shown straight from the memory the processor drew them in, and the next frame starts while the last one is still being drawn.

## The Vulkan bridge

DXVK and vkd3d-proton, and Windows programs that use Vulkan directly, call `vulkan-1.dll`. Raven's `vulkan-1.dll` carries each call to the runtime, which makes it on the host's Vulkan driver.

Most of the bridge is generated from the Vulkan registry, the machine-readable specification of every command and structure (`scripts/generate-vulkan-marshal.py`): each command's arguments, and the structures they point at, are copied between the program and the runtime as the registry describes them. A few are written by hand: surfaces on Windows windows, descriptor updates through templates, and memory shared between processes.

The calls a frame makes most are served beside the runtime's turn, by the calling thread's own host thread: recording command buffers, submitting, acquiring and presenting images, waiting on fences and semaphores, and writing descriptors. A game's render thread is never queued behind another thread's call to the window system.

Memory the program maps is shared memory both sides see, so a buffer the program fills is the buffer the driver reads.

32-bit programs reach the same bridge through a translation of 32-bit Vulkan structures to the 64-bit layout (`vulkan_thunk32.cpp`).

> [!NOTE]
> `RAVEN_VULKAN_INPROCESS=1` loads the host's Vulkan driver into the program itself, so its graphics calls do not cross to the runtime at all. It is experimental and needs the agent (see [Execution](/docs/how-it-works/execution/)).

## Presentation

A Direct3D or Vulkan swap chain presents into a Windows window, but the window on screen is a Wayland or X11 surface. For each window the runtime keeps a host swap chain on that surface. Each present of the program is blitted into the host swap chain's image and presented there; two presents are in flight at once, so the program's next frame overlaps the blit of the previous one.

A window another process owns, as when a browser's GPU process draws the browser's window, is read back into pixels that process shows.

## OpenGL

Programs, 64-bit and 32-bit, get OpenGL through a bridge to the host's OpenGL driver over EGL: calls whose arguments are values pass as they are, calls that read or write memory copy exactly what they use. They can ask for any version and profile your driver has (`WGL_ARB_create_context`), and for windows with several samples or sRGB colours (`WGL_ARB_pixel_format`).

The calls up to OpenGL 3.3 are written by hand; those of OpenGL 4 and of the extensions come from a table made from the OpenGL registry (`scripts/generate-opengl-calls.py`). A program is told only of extensions whose every call the bridge has. A buffer that stays mapped while the card uses it is the driver's own memory, mapped into the program too, where the driver's file allows it, and otherwise a copy kept up to date around each draw.

`glu32` is the bridge too: its quadrics, tessellator and NURBS surfaces are the host's GLU, and the program's callbacks are called while it works. A Windows build of Mesa can be used instead of the bridge with `RAVEN_OPENGL_DIRECTORY`.

## Direct2D and DirectWrite

Direct2D and DirectWrite are Raven's own libraries, built from its sources (`native/guest/raven-d2d1`, `raven-dwrite`). DirectWrite uses your system's fonts, and in a text layout it takes the characters a font lacks from another one and shapes text written from the right as GDI does; Direct2D draws into bitmaps, into GDI device contexts, and onto Direct3D 11 surfaces, with its effects running as pixel shaders on the Direct3D device.

## Shaders

Programs and libraries that compile HLSL at run time call `d3dcompiler`. Raven has its own HLSL compiler (`native/shader`): it compiles to DXBC for shader model 4 and later and to Direct3D 9 bytecode before, with the reflection data programs read back. A shader that fails to compile can be written out with `RAVEN_DUMP_HLSL` for study.

## Where to read

| Path | What it holds |
| --- | --- |
| `native/graphics/vulkan_bridge.cpp`, `vulkan_generated.cpp`, `vulkan_marshal.cpp` | The Vulkan bridge |
| `native/graphics/vulkan_present.cpp` | Swap chains on desktop windows |
| `native/graphics/vulkan_thunk32.cpp` | 32-bit Vulkan |
| `native/graphics/vulkan_inprocess*.c` | The driver inside the program |
| `native/graphics/opengl_bridge.cpp` | OpenGL |
| `native/shader/` | The HLSL compiler |
