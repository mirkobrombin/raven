---
title: "Installation"
order: 1
description: "Download the nightly build of Raven and run it, or build Raven from source; what your Linux system needs either way."
---
There are two ways to get Raven: the **nightly build**, ready to run, or a build from source. The nightly build is the quickest way to try Raven; build from source to work on Raven itself.

## What your system needs

| Need | Why |
| --- | --- |
| Linux on x86_64 | Raven runs Windows programs for x86 and x64 processors |
| glibc 2.34 or later | The nightly build is linked against it (Ubuntu 22.04, Debian 12, Fedora 35 and later) |
| A Wayland desktop, or X11 | Where windows appear; the X11 desktop is experimental |
| A Vulkan driver | Direct3D and Vulkan programs; Mesa's drivers or your vendor's |
| A sound server | PulseAudio, or PipeWire with its PulseAudio service |

**The kernel.** Raven runs best on Linux 5.11 or later, which has Syscall User Dispatch: the program's system calls then reach Raven without a debugger in between. On older kernels Raven falls back to supervising the program with `ptrace`, which works but is slower. Linux 6.14 adds `/dev/ntsync`, which Raven uses for Windows' waits when it is there, and Landlock (5.13) lets Raven confine itself; neither is required. See [Execution](/docs/how-it-works/execution/).

## The nightly build

Each night the latest green `main` is published as [the `nightly` release](https://github.com/mirkobrombin/raven/releases/tag/nightly).

1. Install the libraries the runtime loads. On Ubuntu and Debian:

   ```sh
   sudo apt install libfreetype6 libvulkan1 mesa-vulkan-drivers libegl1 libgl1 libglu1-mesa \
     libwayland-client0 libwayland-egl1 libpixman-1-0 libxkbcommon0 libxkbcommon-x11-0 \
     libxcb1 libxcb-xkb1 libxcb-xfixes0 libxcb-xinput0 libopengl0 libpulse0
   ```

   On Fedora:

   ```sh
   sudo dnf install freetype vulkan-loader mesa-vulkan-drivers libglvnd-egl libglvnd-glx libglvnd-opengl mesa-libGLU \
     libwayland-client libwayland-egl pixman libxkbcommon libxkbcommon-x11 libxcb pulseaudio-libs
   ```

2. Download and unpack it into a folder of its own; the archive has no top folder:

   ```sh
   mkdir -p ~/raven && cd ~/raven
   curl -LO https://github.com/mirkobrombin/raven/releases/download/nightly/raven-nightly-linux-x86_64.tar.gz
   curl -LO https://github.com/mirkobrombin/raven/releases/download/nightly/SHA256SUMS
   sha256sum --check --ignore-missing SHA256SUMS
   tar xzf raven-nightly-linux-x86_64.tar.gz
   ```

3. Put `raven` on your path, so you can type `raven` from anywhere:

   ```sh
   mkdir -p ~/.local/bin
   ln -s ~/raven/runtime/raven ~/.local/bin/raven
   ```

   Raven finds its libraries beside the real file, so the link works from any folder.

The rest of this documentation writes `build/native/raven`, the path of a build from source; with the nightly build, type `raven` instead.

`runtime/` holds the runtime and every library Raven provides, for 64-bit programs and, in `runtime/x86/`, for 32-bit ones, with DXVK and vkd3d-proton for Direct3D. `SOURCE.txt` names the source archive the build was made from, and `LICENSES.md` and `notices/` hold the licenses of everything in it.

**Update** by downloading and unpacking the new archive over the old one. Your programs and settings are in the prefix, not in this folder, so they stay.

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

This minimal build runs console programs and simple windows. Installers and most desktop programs also need the components Raven builds from its sources and pinned upstream libraries: the common controls, the installer services, the text component and the graphics libraries. [Building Raven](/docs/contribute/building/) lists what a build needs, the provisioning scripts and their CMake options, and the [README](https://github.com/mirkobrombin/raven#installation) has the full command.

## Run the tests

```sh
ctest --test-dir build --output-on-failure -j1
```

The October 23, 2026 audit recorded 276 passes and eight failures out of 284 tests. Its publication reference was `21fa2aa2284c8cce9f3b9ae811ee65fcd5134fbf`; it used `RelWithDebInfo`, sanitizers disabled, the provisioned graphics, text and installer components, supplied test applications, qualified font-hash cache overrides and serial CTest execution. The [historical result and tested binary hash](/docs/contribute/#historical-test-result) describe the configuration and the limits of its revision record. This is not a result for the current build: run CTest on your own checkout.

## Update

Pull the new source, then run the configure and build commands again. Take a [prefix snapshot](/docs/run-apps/prefixes/) before trying a new build on an application you care about.

Next: [your first application](/docs/get-started/first-application/).
