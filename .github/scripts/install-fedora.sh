#!/usr/bin/env bash
# Install the Fedora packages one stage of the pipeline needs.
#
#   build     compilers, cross compilers and the libraries the README lists, and the tools the display tests drive, as the configure
#             step registers each of those tests only when it finds what it needs
#   test      the build set plus the drivers and fonts the tests run with
#   policy    only what the policy and compliance checks run
#
# usage: install-fedora.sh build|test|policy
set -euo pipefail

policy=(git python3)
build=(
    "${policy[@]}" cmake make ccache gcc-c++ clang lld bison patch tar xz zstd openssl cargo rust
    wine-devel mingw64-gcc mingw64-gcc-c++ mingw32-gcc mingw32-gcc-c++ mingw64-winpthreads-static mingw32-winpthreads-static
    # DXVK is built from source with Raven's patches.
    meson ninja-build glslang
    wayland-devel wayland-protocols-devel libxkbcommon-devel libxkbcommon-x11-devel libxcb-devel pixman-devel freetype-devel
    # The Wayland desktop is generated from wayland-protocols, and the OpenGL bridge links EGL, GL and GLU.
    mesa-libEGL-devel mesa-libGL-devel mesa-libGLU-devel
    vulkan-loader-devel vulkan-headers openssl-devel
    # The raven command is linked statically, which spares each start the loading of the C++ library.
    glibc-static libstdc++-static
    # The configure step registers the software Vulkan tests only when it finds Mesa's driver manifest, and the ones that run under
    # the validation layer only when it finds the layer.
    mesa-vulkan-drivers vulkan-validation-layers
    # The text component derives the Raven Sans dialog faces from DejaVu with fontTools.
    python3-fonttools
    # The configure step registers the Windows Installer, COM and imaging tests only when it finds wixl to make their packages.
    msitools
    # Display tests start their own headless labwc or Xvfb, and the configure step registers them only when it finds these tools.
    labwc grim wlrctl wtype wl-clipboard wlr-randr xorg-x11-server-Xvfb openbox xdotool xclip xkeyboard-config python3-pillow
    # The tray test plays the desktop's side on a session bus of its own.
    dbus-daemon python3-gobject-base
    # The .NET workflow builds its WinForms window with Mono's mcs, which the configure step looks for.
    mono-devel
    # XAudio2's xWMA voices and media files are decoded by GStreamer, whose tests the configure step registers only when it finds the
    # plugins, and its tools make the film the media tests read.
    gstreamer1 gstreamer1-plugins-base gstreamer1-plugins-base-tools gstreamer1-plugins-good gstreamer1-plugins-ugly-free gstreamer1-plugin-libav
    gstreamer1-plugin-openh264
)
# Text tests ask for Arial, Times New Roman and Courier New, which Raven serves from the Liberation and DejaVu faces it finds
# under /usr/share/fonts.
test=(
    "${build[@]}" mesa-dri-drivers
    # OpenCL on the processor, which the compute test runs its kernels with.
    ocl-icd pocl
    liberation-sans-fonts liberation-serif-fonts liberation-mono-fonts dejavu-sans-fonts dejavu-serif-fonts
    dejavu-sans-mono-fonts
)

case "${1:-}" in
    policy) packages=("${policy[@]}") ;;
    build) packages=("${build[@]}") ;;
    test) packages=("${test[@]}") ;;
    *) echo "usage: $0 build|test|policy" >&2; exit 2 ;;
esac

# A mirror that stays under 100 KB/s for 20 seconds is left for the next one, as a slow one alone can outlast the time of a job.
# While the repository of the updates changes, its mirrors disagree and none has what the index promises; that passes within minutes.
for pause in 30 60 120 240 0; do
    dnf install -y --setopt=install_weak_deps=False --setopt=fastestmirror=True --setopt=max_parallel_downloads=10 \
        --setopt=minrate=100k --setopt=timeout=20 "${packages[@]}" && break
    ((pause)) || exit 1
    dnf clean all
    sleep "$pause"
done
# The library behind the H.264 encoder comes from a repository of its own, whose place Fedora fills with an empty one. The encoder's tests are
# left out without it.
if [[ $1 != policy ]]; then
    dnf install -y --allowerasing --setopt=install_weak_deps=False --setopt=timeout=20 openh264 || echo "no openh264: the H.264 encoder is not tested" >&2
fi
dnf clean all
