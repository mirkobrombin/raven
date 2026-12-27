#!/usr/bin/env bash
# Runs one group of the comparison of runtimes inside the test image, with /dev/ntsync handed to the container.
#
# usage: benchmark-group.sh GROUP REPEATS
set -euo pipefail

dnf install -y --setopt=install_weak_deps=False git python3
.github/scripts/install-fedora.sh test
# The 32-bit halves of Wine and Soda, which the setup programs run in, are 32-bit programs of the host. Both widths of a library come
# from one build, which the programs of it have to match.
dnf install -y --setopt=install_weak_deps=False glibc.i686 freetype.i686 fontconfig.i686 gnutls.i686 libwayland-client.i686 \
    libwayland-egl.i686 libxkbcommon.i686 mesa-libEGL.i686 vulkan-loader.i686 dbus-libs.i686 libunwind.i686 \
    freetype fontconfig gnutls dbus-libs libunwind
dnf install -y --setopt=install_weak_deps=False wine
dnf upgrade -y zstd
install -d -m 0700 "${XDG_RUNTIME_DIR}"
tar --zstd -xf /opt/ci/runtimes.tar.zst -C /opt/ci
python3 scripts/benchmark-suite.py "$1" /opt/ci/programs /opt/ci/work "/opt/ci/result-$1.json" --repeats "$2" \
    --runtime raven=/opt/ci/raven/runtime/raven --runtime wine=/usr/bin/wine --runtime soda=/opt/ci/soda/bin/wine
