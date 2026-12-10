#!/usr/bin/env python3
"""Puts a release together (docs/design.md, section 8): the launcher, what
it runs, and this repository's builder files. Nothing of the game: the
builder files are taken from git (tracked files only), so work/, build/
and anything made from a set cannot get in.

usage: python3 -I tools/package_release.py windows LAUNCHER.exe OUTDIR [--version V]
       python3 -I tools/package_release.py linux LAUNCHER OUTDIR [--version V] [--sdl DIR]

--sdl DIR: an SDL3 built for the release (DIR/lib/libSDL3.so.0, DIR/include/SDL3, DIR/LICENSE.txt) goes
into the Linux package, so a PC needs none of its own.

  windows: vf4ft-launcher.exe, SDL3.dll (SDL's official build), python/
           (the embeddable Python from python.org), builder/
  linux:   vf4ft-launcher, builder/ (Python and SDL3 are the system's)

Both also get release.json: the version (the builder's VERSION), the
platform and the GitHub repository, which the launcher's updater reads
(tools/update.py, docs/design.md section 24). A folder without it is a
development build and never updates itself. --version V packages it as V
(release.json and the packaged builder's VERSION), for testing updates.
A release's zip is named vf4ft-VERSION-PLATFORM.zip: the updater looks for
that name among a release's files.

OUTDIR is made fresh, then zipped beside itself as OUTDIR.zip. When LAUNCHER
is in a CMake build folder it is rebuilt there first, so a launcher older
than its sources cannot get in (M5's first release had one built before
--do and --exit existed).
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vf4build import toolchain  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# python.org, over HTTPS, 2026-11-12 (the release page gives a sigstore bundle, no hash)
PYTHON_EMBED = ("https://www.python.org/ftp/python/3.14.10/python-3.14.10-embed-amd64.zip",
                "90905e64a840557d8c1bc4f5b74db3d7ee85e3ffb217611cac1c7813acea4159")
BUILDER_PATHS = ["LICENSE", "README.md", "docs", "meta", "runtime", "tools", "translator"]
REPO = "djanice1980/VF4-Final-Tuned-Rev-B-Recomp"      # where the updater looks for releases


def tracked(paths):
    r = subprocess.run(["git", "-C", ROOT, "ls-files", "-z", "--"] + paths, capture_output=True, check=True)
    return [p for p in r.stdout.decode().split("\0") if p]


def fresh_launcher(launcher):
    """rebuilds the launcher in its CMake build folder, if it is in one"""
    d = os.path.dirname(os.path.abspath(launcher))
    if not os.path.isfile(os.path.join(d, "CMakeCache.txt")):
        print("%s: not in a CMake build folder; packaged as it is" % launcher)
        return
    print("rebuilding the launcher in", d, flush=True)
    r = subprocess.run(["cmake", "--build", d, "--target", "vf4ft-launcher"])
    if r.returncode != 0:
        sys.exit("the launcher did not build")


def uncommitted(paths):
    """[(path, tracked)] of the files that differ from the last commit; an
    untracked file (git status "??") is not packaged, since the builder's
    files are the tracked ones (tracked())"""
    r = subprocess.run(["git", "-C", ROOT, "status", "--porcelain", "--"] + paths, capture_output=True, check=True)
    return [(line[3:], not line.startswith("??")) for line in r.stdout.decode().splitlines()]


def python_embed(dest):
    url, sha = PYTHON_EMBED
    cache = os.path.join(toolchain.cache_dir(), os.path.basename(url))
    if not os.path.isfile(cache) or hashlib.sha256(open(cache, "rb").read()).hexdigest() != sha:
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        print("downloading", url)
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "vf4ft-builder"})) as r:
            data = r.read()
        if hashlib.sha256(data).hexdigest() != sha:
            sys.exit("%s: SHA-256 is not the pinned one" % url)
        with open(cache, "wb") as f:
            f.write(data)
    with zipfile.ZipFile(cache) as z:
        z.extractall(dest)


# the release's READ ME.txt: how to install it (README.md's "Installing a
# release" says the same)
README_WINDOWS = """VF4 Final Tuned recomp %s: the builder and launcher

This download contains none of the game. The launcher builds the game on
your PC from your own MAME vf4tuned set: vf4tuned.zip and its GD-ROM,
vf4tuned/gds-0036f.chd.

ON WINDOWS
1. Extract this zip into a folder of its own, for example C:\\Games\\VF4FT.
2. Run vf4ft-launcher.exe.
3. Game files: Use this set (the one it found), or Choose folder... and
   pick the folder that holds vf4tuned.zip.
4. Build: the game goes into game\\ beside the launcher, or elsewhere with
   Change.... Press Build. The first build downloads about 200 MB of
   compiler and takes a few minutes.
5. Play. Optional: to have the game in your Steam library too, press
   Add to Steam on the Play page. Steam takes a new shortcut only while it
   is closed, so if Steam is open the launcher asks you to exit it (Steam
   menu, Exit) and then choose Try again. The entry gets its pictures in
   Steam's library, made from your own build (about half a minute the
   first time). Press it again any time to recreate the shortcut.
   (Steam has no description for a game added this way.)
   Or turn on Start the game directly on the Play page: from then on the
   launcher opens the game straight away, and the game's menu has Open
   the launcher.

ON LINUX OR A STEAM DECK (through Steam's Proton)
1. Extract this zip into a folder of its own, for example ~/Games/vf4ft.
2. In Steam: Games menu, Add a Non-Steam Game to My Library, Browse, set
   the file type to All Files, pick vf4ft-launcher.exe in that folder,
   Add Selected Programs.
3. Right-click the new entry, Properties. Its name (the file's name at
   first) can be changed at the top, to Virtua Fighter 4 Final Tuned for
   example. Compatibility: tick "Force the use of a specific Steam Play
   compatibility tool" and choose Proton Experimental.
4. Start it from your Steam library, do steps 3 and 4 above, and press
   Play: the game starts under the same Proton. This entry is how you
   play from now on. To have it open the game straight away, turn on
   Start the game directly on the Play page; the game's menu then has
   Open the launcher.
If Wine is installed (opening vf4ft-launcher.exe from your file manager
starts it), steps 2 and 3 can be done by the launcher instead: open it with
Steam closed and press Add to Steam on the Play page (after Game files and
Build). It adds itself to your Linux Steam, named Virtua Fighter 4 Final
Tuned, set to Proton Experimental and with its pictures.
On a Steam Deck, do steps 1 to 3 in Desktop Mode and step 4 in Game Mode.
Plain Wine is not supported for playing: the game runs through Proton.
Under plain Wine, Play first says what to expect and offers Add to Steam.

Cards: Settings, Cards tab. Each player can have a card, as on a cabinet:
it keeps the character, rank, record, items and colors. New makes a ready
card with every item and opens the card editor (ring name, character,
rank, costume colors and worn items); Player 1 and Player 2 give the
chosen card to a player. The game's menu swaps cards between games.

Updates: the launcher checks for a newer release when it starts and
offers Update now. Your saves and settings stay.

More: builder/README.md. The launcher's fonts are Noto Sans and Noto Sans
Mono, under the SIL Open Font License 1.1: builder/runtime/ui/OFL.txt.
"""

README_LINUX = """VF4 Final Tuned recomp %s: the builder and launcher

This download contains none of the game. The launcher builds the game on
your PC from your own MAME vf4tuned set: vf4tuned.zip and its GD-ROM,
vf4tuned/gds-0036f.chd.

1. Extract this archive into a folder of its own, for example ~/Games/vf4ft.
2. Run vf4ft-launcher.
3. Game files: Use this set (the one it found), or Choose folder... and
   pick the folder that holds vf4tuned.zip.
4. Build: the game goes into game/ beside the launcher, or elsewhere with
   Change.... Press Build.
5. Play.

Cards: Settings, Cards tab. Each player can have a card, as on a cabinet:
it keeps the character, rank, record, items and colors. New makes a ready
card with every item and opens the card editor (ring name, character,
rank, costume colors and worn items); Player 1 and Player 2 give the
chosen card to a player. The game's menu swaps cards between games.

More: builder/README.md. The launcher's fonts are Noto Sans and Noto Sans
Mono, under the SIL Open Font License 1.1: builder/runtime/ui/OFL.txt.
"""


NEEDS_LINUX_OWN_SDL = """
What your PC needs: a 64-bit x86 Linux with a C compiler and Python 3.
  Arch, CachyOS:     sudo pacman -S --needed clang python
  Debian, Ubuntu:    sudo apt install clang python3
  Fedora:            sudo dnf install clang python3
SDL3 comes with this download (libSDL3.so.0, under the zlib license:
"SDL3 license.txt"); the game is built against it and takes a copy.
tools: builder/tools/install_linux_desktop.sh adds a menu entry.
"""

NEEDS_LINUX_SYSTEM_SDL = """
What your PC needs: a 64-bit x86 Linux with a C compiler, Python 3, and
SDL3 3.4 or later with its headers.
  Arch, CachyOS:     sudo pacman -S --needed clang python sdl3 pkgconf
  Debian, Ubuntu:    sudo apt install clang python3 libsdl3-dev pkg-config
  Fedora:            sudo dnf install clang python3 SDL3-devel pkgconf
tools: builder/tools/install_linux_desktop.sh adds a menu entry.
"""


def isa_check(path):
    """A Linux program for a release must not be marked for more than the baseline processor (docs/design.md
    section 130): a program linked on a distribution built for newer processors takes that mark from the C
    library's start-up code, and no other PC's C library starts it on an older processor. The launcher for a
    release is built by tools/build_launcher_linux.sh."""
    try:
        notes = subprocess.run(["readelf", "-n", path], capture_output=True, text=True).stdout
    except OSError:
        sys.exit("readelf is needed to check %s (binutils)" % path)
    for line in notes.splitlines():
        if "ISA needed" in line and any(v in line for v in ("x86-64-v2", "x86-64-v3", "x86-64-v4")):
            sys.exit("%s is marked for newer processors only (%s): it would not start on others.\n"
                     "Build the release's launcher with tools/build_launcher_linux.sh" % (path, line.strip()))


def stale_check(path):
    """The Linux launcher is built apart from the CMake folders (tools/build_launcher_linux.sh), so nothing
    rebuilds it here. One older than a source it is made from is refused: the Linux packages of 0.5.37 to
    0.5.41 carried the launcher built for 0.5.36."""
    built = os.path.getmtime(path)
    newer = []
    for d in ("launcher", "ui", "host"):
        top = os.path.join(ROOT, "runtime", d)
        for name in sorted(os.listdir(top)):
            if name.endswith((".c", ".h")) and os.path.getmtime(os.path.join(top, name)) > built:
                newer.append("runtime/%s/%s" % (d, name))
    if newer:
        sys.exit("%s is older than %d of its sources (%s%s).\n"
                 "Build the release's launcher again with tools/build_launcher_linux.sh"
                 % (path, len(newer), ", ".join(newer[:4]), ", ..." if len(newer) > 4 else ""))


def main():
    a = sys.argv[1:]
    version = None
    sdl_dir = None
    if "--sdl" in a:
        i = a.index("--sdl")
        if i + 1 >= len(a):
            sys.exit(__doc__)
        sdl_dir = os.path.abspath(a[i + 1])
        del a[i:i + 2]
    if len(a) == 5 and a[3] == "--version":
        version = a.pop(4)
        a.pop(3)
    if len(a) != 3 or a[0] not in ("windows", "linux") or (version is not None and not re.fullmatch(
            r"\d+\.\d+\.\d+(-[0-9A-Za-z.-]+)?", version)):
        sys.exit(__doc__)
    kind, launcher, out = a[0], a[1], os.path.abspath(a[2])
    fresh_launcher(launcher)
    for p, is_tracked in uncommitted(BUILDER_PATHS):
        if is_tracked:
            print("warning: not committed, packaged as it is now:", p)
        else:
            print("warning: not tracked by git, LEFT OUT (git add it to package it):", p)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    files = tracked(BUILDER_PATHS)
    for p in files:
        d = os.path.join(out, "builder", p)
        os.makedirs(os.path.dirname(d), exist_ok=True)
        shutil.copy2(os.path.join(ROOT, p), d)
    init = os.path.join(out, "builder", "tools", "vf4build", "__init__.py")
    src = open(init, encoding="utf-8").read()
    m = re.search(r'^VERSION = "([^"]+)"$', src, re.M)
    if not m:
        sys.exit("%s has no VERSION line" % init)
    if version and version != m[1]:
        print("packaged as %s (the builder says %s)" % (version, m[1]))
        with open(init, "w", encoding="utf-8") as f:
            f.write(src[:m.start(1)] + version + src[m.end(1):])
    with open(os.path.join(out, "release.json"), "w", encoding="utf-8") as f:
        json.dump({"version": version or m[1], "platform": kind, "repo": REPO}, f, indent=2)
        f.write("\n")
    if kind == "linux":
        isa_check(launcher)
        stale_check(launcher)
    shutil.copy2(launcher, os.path.join(out, os.path.basename(launcher)))
    if kind == "linux" and sdl_dir:
        # SDL3 for the release (docs/design.md section 124): its library beside the launcher, its headers
        # for the game's build, its license. Built by tools/build_sdl_linux.sh for an older C library
        # than the one the release is made on
        lib = os.path.join(sdl_dir, "lib", "libSDL3.so.0")
        inc = os.path.join(sdl_dir, "include", "SDL3")
        lic = os.path.join(sdl_dir, "LICENSE.txt")
        for need in (lib, os.path.join(inc, "SDL.h"), lic):
            if not os.path.exists(need):
                sys.exit("--sdl %s: no %s" % (sdl_dir, os.path.relpath(need, sdl_dir)))
        shutil.copy2(os.path.realpath(lib), os.path.join(out, "libSDL3.so.0"))
        shutil.copytree(inc, os.path.join(out, "sdl3", "include", "SDL3"))
        shutil.copy2(lic, os.path.join(out, "SDL3 license.txt"))
        print("SDL3 from %s is in the package" % sdl_dir)
    elif kind == "linux":
        print("no --sdl: this package uses the system's SDL3 (3.4 or later), for the launcher and for the game's build")
    if kind == "windows":
        sdl = toolchain.fetch("sdl3-mingw")
        shutil.copy2(os.path.join(sdl, "x86_64-w64-mingw32", "bin", "SDL3.dll"), out)
        python_embed(os.path.join(out, "python"))
    with open(os.path.join(out, "READ ME.txt"), "w", newline="\r\n" if kind == "windows" else "\n") as f:
        f.write((README_WINDOWS if kind == "windows" else README_LINUX) % (version or m[1]))
        if kind == "linux":
            f.write(NEEDS_LINUX_OWN_SDL if sdl_dir else NEEDS_LINUX_SYSTEM_SDL)
    zpath = out.rstrip(os.sep) + ".zip"
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for dirpath, _, names in os.walk(out):
            for n in names:
                full = os.path.join(dirpath, n)
                arcname = os.path.relpath(full, os.path.dirname(out))
                # keep the Unix permission bits (executable bit) for the native
                # Linux release: its launcher, game and helper scripts must run
                # after the archive is extracted (docs/design.md section 8).
                zi = zipfile.ZipInfo.from_file(full, arcname)
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = (os.stat(full).st_mode & 0xFFFF) << 16
                with open(full, "rb") as f:
                    z.writestr(zi, f.read())
    print("%d builder files; %s (%d MB)" % (len(files), zpath, os.path.getsize(zpath) // 1000000))


if __name__ == "__main__":
    main()
