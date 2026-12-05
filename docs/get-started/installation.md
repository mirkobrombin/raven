---
title: "Installation"
description: "Build Raven from source on Linux x86_64."
---
Raven is built from source for now. Prebuilt releases are on the way.

## Requirements

| Requirement | Used for |
| --- | --- |
| Linux x86_64 | The host Raven runs on |
| CMake 3.20 or later | Build configuration |
| A C++20 compiler | The runtime |
| Python 3.11 or later | Provisioning and test scripts |
| Git and an internet connection | The source and the pinned test downloads |
| x86_64 and i686 MinGW-w64 | Windows test programs in both widths |

Package names change from one distribution to another; install the compiler and development headers your distribution provides. Both MinGW-w64 toolchains are needed, even on a 64-bit host, because the tests cover 32 and 64-bit programs.

## Get the source

```sh
git clone https://github.com/mirkobrombin/raven.git
cd raven
```

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j2
```

The first configuration downloads pinned releases of Notepad++, SQLite and BusyBox for the tests and checks their SHA-256 hashes. The runtime ends up in `build/native/raven`; there is nothing to install system-wide, and the rest of this documentation uses that path.

## Desktop and graphics

Graphical programs need Wayland and the development files of the graphics stack: Wayland, xkbcommon, pixman, FreeType and Vulkan. The tested setup adds libpng 1.6.59, a font-enabled CPU build of Skia, Liberation fonts, DXVK and vkd3d-proton.

The basic build does not include the guest controls, installer libraries or text-layout component. Prepare those before following the first-application guide. Their build tools must be on `PATH`: Clang, `widl`, Bison, `patch`, and the MinGW-w64 compilers and resource compilers for both architectures.

Run these commands from the Raven source directory:

```sh
export RAVEN_COMPONENTS_DIR="$HOME/.local/share/raven-components"
python3 scripts/provision-controls.py --output "$RAVEN_COMPONENTS_DIR/controls64" --arch x64
python3 scripts/provision-controls.py --output "$RAVEN_COMPONENTS_DIR/controls32" --arch x86
python3 scripts/provision-installer.py --output "$RAVEN_COMPONENTS_DIR/installer64" --arch x64
python3 scripts/provision-installer.py --output "$RAVEN_COMPONENTS_DIR/installer32" --arch x86
python3 scripts/provision-text.py --output "$RAVEN_COMPONENTS_DIR/text"
python3 scripts/provision-rtl.py --output "$RAVEN_COMPONENTS_DIR/rtl"
python3 scripts/provision-roots.py --output "$RAVEN_COMPONENTS_DIR/roots"
```

Then configure their paths and rebuild. The build copies the selected guest components beside the runtime, with the 32-bit components in its `x86` directory:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DRAVEN_CONTROLS_COMPONENT_DIR="$RAVEN_COMPONENTS_DIR/controls64" \
  -DRAVEN_CONTROLS32_COMPONENT_DIR="$RAVEN_COMPONENTS_DIR/controls32" \
  -DRAVEN_INSTALLER_COMPONENT_DIR="$RAVEN_COMPONENTS_DIR/installer64" \
  -DRAVEN_INSTALLER32_COMPONENT_DIR="$RAVEN_COMPONENTS_DIR/installer32" \
  -DRAVEN_TEXT_COMPONENT_PATH="$RAVEN_COMPONENTS_DIR/text/raven-text.dll" \
  -DRAVEN_RTL_COMPONENT_PATH="$RAVEN_COMPONENTS_DIR/rtl/raven-rtl.dll" \
  -DRAVEN_ROOT_CERTIFICATE_DIRECTORY="$RAVEN_COMPONENTS_DIR/roots"
cmake --build build -j2
```
