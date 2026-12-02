#!/bin/sh
# Builds SDL3 for the native Linux release (docs/design.md section 124): a libSDL3.so.0 that runs with an
# older C library than the PC the release is made on has, so that the release's own SDL3 runs on older
# distributions too. It is built in a container of an older distribution, from an SDL source folder.
#
#   tools/build_sdl_linux.sh SDL_SOURCE OUT [IMAGE]
#
#   SDL_SOURCE  SDL3's source (a release's, 3.4 or later); mounted read-only
#   OUT         a new folder: lib/libSDL3.so.0, include/SDL3/, LICENSE.txt, built-on.txt
#               (tools/package_release.py linux ... --sdl OUT takes it from there)
#   IMAGE       the container's image (debian:bullseye: C library 2.31)
#
# Needs docker. The container downloads the distribution's build packages (compiler, CMake, and the
# headers of what SDL talks to: Wayland, X11, audio, input); nothing of them goes into the release
# but what the compiler puts into libSDL3.so.0. SDL finds the system's own Wayland, X11, audio and
# Vulkan libraries when it runs, by loading them: none is linked in.
set -eu
[ $# -ge 2 ] || { sed -n '2,16p' "$0"; exit 2; }
SRC=$(cd "$1" && pwd)
OUT=$2
IMAGE=${3:-debian:bullseye}
[ -f "$SRC/include/SDL3/SDL.h" ] || { echo "$SRC is not SDL3's source" >&2; exit 1; }
[ ! -e "$OUT" ] || { echo "$OUT is there already: name a new folder" >&2; exit 1; }
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
docker run --rm -v "$SRC":/src:ro -v "$OUT":/out -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" "$IMAGE" sh -euc '
    export DEBIAN_FRONTEND=noninteractive
    # Debian 11 is past its end of life: its security archive no longer has the files its own index names,
    # and the image has that archive'"'"'s newer libraries, so the base archive alone does not fit either
    # (both tried on 2026-12-01). The image names Debian'"'"'s snapshot service for the day it was made,
    # commented out: those lines are used, and the others left out. One matching set, the same every time
    if grep -q "^# deb http://snapshot.debian.org" /etc/apt/sources.list; then
        sed -i -e "/^deb /d" -e "s/^# deb http:\/\/snapshot/deb http:\/\/snapshot/" /etc/apt/sources.list
    fi
    apt-get -o Acquire::Check-Valid-Until=false update -q
    apt-get install -y -q --no-install-recommends build-essential cmake ninja-build pkg-config \
        libwayland-dev libxkbcommon-dev wayland-protocols libegl1-mesa-dev libgles2-mesa-dev libdrm-dev libgbm-dev \
        libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev \
        libpulse-dev libasound2-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libibus-1.0-dev libvulkan-dev
    cmake -S /src -B /tmp/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=ON -DSDL_STATIC=OFF \
        -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_INSTALL_DOCS=OFF -DCMAKE_INSTALL_PREFIX=/tmp/inst -DCMAKE_INSTALL_LIBDIR=lib
    cmake --build /tmp/build
    cmake --install /tmp/build
    mkdir -p /out/lib /out/include
    cp -L /tmp/inst/lib/libSDL3.so.0 /out/lib/libSDL3.so.0
    cp -r /tmp/inst/include/SDL3 /out/include/SDL3
    cp /src/LICENSE.txt /out/LICENSE.txt
    { . /etc/os-release; echo "$PRETTY_NAME"; ldd --version | head -1; gcc --version | head -1; } > /out/built-on.txt
    chown -R "$HOST_UID:$HOST_GID" /out
'
echo "SDL3 built: $OUT"
cat "$OUT/built-on.txt"
# what it asks of a PC's C library
command -v objdump > /dev/null && echo "it needs the C library up to: $(objdump -T "$OUT/lib/libSDL3.so.0" | grep -o 'GLIBC_[0-9.]*' | sort -V | tail -1)"
