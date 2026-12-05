---
title: "Building Raven"
order: 1
description: "What a build needs, the minimal build, the components that complete it, and the build options worth knowing."
covers: ["CMakeLists.txt", "native/CMakeLists.txt", ".github/scripts/install-fedora.sh", ".github/scripts/components.sh", "scripts/provision-rtl.py", "scripts/provision-controls.py", "scripts/provision-installer.py", "scripts/provision-text.py", "scripts/provision-roots.py"]
---
Raven builds with CMake. One build produces the Linux runtime (`build/native/raven`) and Raven's own Windows libraries, compiled with MinGW-w64 for both 64-bit and 32-bit programs.

## What a build needs

| Need | For |
| --- | --- |
| CMake 3.20, a C++20 compiler, Python 3.11 | The runtime |
| MinGW-w64 13 for x86_64 and i686 | Raven's Windows libraries and the test programs |
| Rust (`cargo`) | The PE reader and the waits |
| clang, widl, bison, patch | The installer components |
| Wayland, xkbcommon, pixman, FreeType, Vulkan | Desktop programs |
| EGL, GL, GLU | OpenGL programs |
| libxcb with xkb, xfixes and xinput, xkbcommon-x11 | The experimental X11 desktop, optionally |
| OpenSSL | Certificate chains, Schannel, HTTPS and the CryptoAPI ciphers, optionally |

`.github/scripts/install-fedora.sh build` installs on Fedora exactly what the continuous integration builds with; `test` adds the drivers and fonts the tests run with.

The configure step checks what it finds and builds what it can: a part whose libraries are missing is left out, and so are the tests that need it. Read the configure output to see what your build has.

## A minimal build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j2
```

It runs console programs and simple windows.

## The components

Most desktop programs and every installer also need the common controls, the shell dialogs and the installer services. Raven builds them from its own sources and from pinned upstream libraries, through the `scripts/provision-*.py` tools, then points CMake at them:

| Tool | Provides | CMake option |
| --- | --- | --- |
| `provision-rtl.py` | The runtime library the components link | `RAVEN_RTL_COMPONENT_PATH` |
| `provision-controls.py` | Common controls and shell dialogs, per width | `RAVEN_CONTROLS_COMPONENT_DIR`, `RAVEN_CONTROLS32_COMPONENT_DIR` |
| `provision-installer.py` | The installer services, per width | `RAVEN_INSTALLER_COMPONENT_DIR`, `RAVEN_INSTALLER32_COMPONENT_DIR` |
| `provision-graphics.py` | DXVK and vkd3d-proton, at pinned releases | `RAVEN_DXVK_PE64_DIR`, `RAVEN_DXVK_PE32_DIR`, `RAVEN_VKD3D_PE64_DIR` |
| `provision-roots.py` | Root certificates, for installers that check signatures | `RAVEN_ROOT_CERTIFICATE_DIRECTORY` |
| `provision-text.py` | Skia on the CPU and the fonts | `RAVEN_SKIA_SOURCE`, `RAVEN_SKIA_LIBRARY`, `RAVEN_FONT_DIRECTORY` |

The [README](https://github.com/mirkobrombin/raven#installation) has the full command. Every download is checked against the SHA-256 pinned beside it. `.github/scripts/components.sh options` prints the options the continuous integration passes, one per line.

## Options

| Option | Default | Effect |
| --- | --- | --- |
| `CMAKE_BUILD_TYPE` | none | `RelWithDebInfo` is what the tests and releases use |
| `RAVEN_DESKTOP_WAYLAND` | `ON` | Build the Wayland desktop when its libraries are found |
| `RAVEN_DESKTOP_X11` | `ON` | Build the X11 desktop when its libraries are found |
| `RAVEN_SANITIZERS` | `OFF` | Build with AddressSanitizer and UndefinedBehaviorSanitizer |

## The source tree

| Path | What it holds |
| --- | --- |
| `native/main.cpp`, `launcher.cpp` | The launcher |
| `native/cpu/` | Running the program's code, the agent, 32-bit programs |
| `native/nt/` | The NT layer: processes, threads, memory, objects, files, the registry, the sandbox, the loader's search |
| `native/waits/`, `native/model/` | Waits on kernel objects in Rust, and their TLA+ model |
| `native/pe/`, `native/peparse/` | Images in memory, and the PE reader in Rust |
| `native/desktop/` | The window manager, GDI, input, Wayland and X11 |
| `native/graphics/`, `native/shader/` | The Vulkan and OpenGL bridges, presentation, the HLSL compiler |
| `native/guest/` | Raven's own Windows libraries, one folder each |
| `native/vst/` | Windows VST 3 plugins in Linux hosts |
| `native/upstream/` | Components from other projects, each with its origin and license |
| `native/fuzz/` | Fuzzers for the decoders |
| `scripts/` | Provisioning, generators, and the application tests |
| `testdata/` | Test programs and their sources |
| `docs/` | This documentation |

See [How Raven works](/docs/how-it-works/) for what each part does.
