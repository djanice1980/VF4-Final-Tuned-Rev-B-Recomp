#!/bin/sh
# Builds the launcher for the native Linux release (docs/design.md sections 124 and 130) in a container of an
# older distribution, against the SDL3 tools/build_sdl_linux.sh made there.
#
#   tools/build_launcher_linux.sh SDL_DIR OUT [IMAGE]
#
#   SDL_DIR  tools/build_sdl_linux.sh's output (lib/libSDL3.so.0, include/SDL3); mounted read-only
#   OUT      a new folder: vf4ft-launcher, built-on.txt
#            (tools/package_release.py linux OUT/vf4ft-launcher ... takes it from there)
#   IMAGE    the container's image (debian:bullseye: C library 2.31)
#
# Why not the launcher built on the PC the release is made on: a program takes the C library's own start-up
# code from the PC it is linked on, and with it that code's mark of the processor it was compiled for. A
# distribution built for newer processors (CachyOS's v3 and v4 editions) marks every program linked on it so,
# and the C library of any other PC then refuses to start the program on an older processor ("CPU ISA level
# is lower than required"), though the program's own code would run there. Debian's start-up code asks for
# the baseline, and a launcher built there also runs with an older C library.
#
# Needs docker. The container downloads Debian's compiler packages.
set -eu
[ $# -ge 2 ] || { sed -n '2,19p' "$0"; exit 2; }
SDL=$(cd "$1" && pwd)
OUT=$2
IMAGE=${3:-debian:bullseye}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ -f "$SDL/lib/libSDL3.so.0" ] && [ -f "$SDL/include/SDL3/SDL.h" ] || { echo "$SDL is not tools/build_sdl_linux.sh's output" >&2; exit 1; }
[ ! -e "$OUT" ] || { echo "$OUT is there already: name a new folder" >&2; exit 1; }
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
docker run --rm -v "$ROOT/runtime":/src:ro -v "$SDL":/sdl:ro -v "$OUT":/out -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" "$IMAGE" sh -euc '
    export DEBIAN_FRONTEND=noninteractive
    # (the image names Debian'"'"'s snapshot service for the day it was made: tools/build_sdl_linux.sh says why)
    if grep -q "^# deb http://snapshot.debian.org" /etc/apt/sources.list; then
        sed -i -e "/^deb /d" -e "s/^# deb http:\/\/snapshot/deb http:\/\/snapshot/" /etc/apt/sources.list
    fi
    apt-get -o Acquire::Check-Valid-Until=false update -q
    apt-get install -y -q --no-install-recommends build-essential
    cd /src
    gcc -O3 -DNDEBUG -std=gnu11 -Wall -Wextra -Ihost -Iui -I/sdl/include \
        launcher/launcher.c host/settings.c host/cards.c host/devices.c host/compositor.c \
        ui/ui.c ui/fonts.c ui/options.c ui/kofi_badge.c ui/card_editor.c ui/controls.c \
        /sdl/lib/libSDL3.so.0 -lm "-Wl,-rpath,\$ORIGIN" -o /out/vf4ft-launcher
    { . /etc/os-release; echo "$PRETTY_NAME"; ldd --version | head -1; gcc --version | head -1; } > /out/built-on.txt
    chown -R "$HOST_UID:$HOST_GID" /out
'
echo "the launcher built: $OUT/vf4ft-launcher"
cat "$OUT/built-on.txt"
if command -v readelf > /dev/null; then
    echo "the processor it is marked for: $(readelf -n "$OUT/vf4ft-launcher" | grep -i 'ISA needed' | sed 's/^.*needed: //')"
    echo "it needs the C library up to: $(objdump -T "$OUT/vf4ft-launcher" | grep -o 'GLIBC_[0-9.]*' | sort -V | tail -1)"
fi
