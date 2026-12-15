"""The pinned compiler and SDL3, downloaded once into the builder's cache
and checked by SHA-256 (docs/design.md, section 3).

  llvm-mingw   clang, lld and the mingw-w64 headers and libraries: makes
               the Windows exe, on Windows or on Linux
  SDL3         the official prebuilt package for mingw (SDL3.dll and its
               import library)

Both are freely redistributable. For the native Linux build the system's
own C compiler and SDL3 are used instead (nothing is downloaded).

And one file that is NOT this project's and not freely redistributable,
fetched only when the player asks for it and has been told (docs/design.md
section 122):

  nvidia-dlss  NVIDIA's model for DLSS Super Resolution, from NVIDIA's own
               repository, under NVIDIA's license (FILES has what the
               player is told: its name, where from, how large, the license)
"""
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

LLVM_MINGW_VER = "20261104"
SDL3_VER = "3.4.20"
_GH = "https://github.com"
PINS = {
    "llvm-mingw-linux": (
        "%s/mstorsjo/llvm-mingw/releases/download/%s/llvm-mingw-%s-ucrt-ubuntu-22.04-x86_64.tar.xz"
        % (_GH, LLVM_MINGW_VER, LLVM_MINGW_VER),
        "919380403de87dca3c581c2053230cd298af5e891286628ba0613b7fed370926", 84104244),
    "llvm-mingw-windows": (
        "%s/mstorsjo/llvm-mingw/releases/download/%s/llvm-mingw-%s-ucrt-x86_64.zip"
        % (_GH, LLVM_MINGW_VER, LLVM_MINGW_VER),
        "552191b5754c49a5a20723276a6fc56541ea1922c4c50b7b669022333fc1b40f", 191037046),
    "sdl3-mingw": (
        "%s/libsdl-org/SDL/releases/download/release-%s/SDL3-devel-%s-mingw.zip" % (_GH, SDL3_VER, SDL3_VER),
        "5d321d3d2d499cfabad3023921e4b56bbec03558060f4e195ce626d200126442", 5475969),
}


# Single files, kept as they come (fetch_file): name -> (url, SHA-256, size, the file's name, whose it is and
# under what terms). THE ONE PLACE these facts are written: the launcher's note to the player is made from
# them (tools/fetch_upscaler.py info), so a new version of NVIDIA's file is a change here and nowhere else. NVIDIA's model is pinned to a commit of NVIDIA's repository, so the address always gives
# the same file; the SHA-256 is checked all the same.
NVIDIA_DLSS_VER = "310.9.16"
_NVIDIA_DLSS_COMMIT = "9981c6350dc58c0ce21f024fd65e31e851c31689"      # NVIDIA/DLSS, tag v310.9.16
AMD_FSR_SDK_VER = "2.4.0"
_AMD_FSR_URL = ("https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/"
                "7539ae8b6568ad29ed78a753404351daf3b5cca7/Kits/FidelityFX/signedbin/")      # tag v2.4.0
FILES = {
    "nvidia-dlss-linux": (
        "https://raw.githubusercontent.com/NVIDIA/DLSS/%s/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.%s"
        % (_NVIDIA_DLSS_COMMIT, NVIDIA_DLSS_VER),
        "30982c937afed85c96b8d313323de9a650a2eec6de1bb0f714b21750f4ce98f6", 59481944,
        "libnvidia-ngx-dlss.so.%s" % NVIDIA_DLSS_VER,
        {"owner": "NVIDIA Corporation",
         "version": NVIDIA_DLSS_VER,
         "repo": "github.com/NVIDIA/DLSS",
         "license": "github.com/NVIDIA/DLSS/blob/v%s/LICENSE.txt" % NVIDIA_DLSS_VER}),
    # the same model for the Windows game (docs/design.md section 127)
    "nvidia-dlss-windows": (
        "https://raw.githubusercontent.com/NVIDIA/DLSS/%s/lib/Windows_x86_64/rel/nvngx_dlss.dll" % _NVIDIA_DLSS_COMMIT,
        "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e", 58956912,
        "nvngx_dlss.dll",
        {"owner": "NVIDIA Corporation",
         "version": NVIDIA_DLSS_VER,
         "repo": "github.com/NVIDIA/DLSS",
         "license": "github.com/NVIDIA/DLSS/blob/v%s/LICENSE.txt" % NVIDIA_DLSS_VER}),
    # AMD FSR for the Windows game (docs/design.md section 128): the loader and the upscaler, from AMD's
    # repository at the commit of its release
    "amd-fsr-loader-windows": (
        _AMD_FSR_URL + "amd_fidelityfx_loader_vk.dll",
        "38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9", 39184,
        "amd_fidelityfx_loader_vk.dll",
        {"owner": "Advanced Micro Devices, Inc.",
         "version": AMD_FSR_SDK_VER,
         "repo": "github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK",
         "license": "Kits/FidelityFX/docs/license.md in that repository (release v%s)" % AMD_FSR_SDK_VER}),
    # the DirectX 12 renderer's pair (docs/design.md section 173), from the same release
    "amd-fsr-loader-dx12-windows": (
        _AMD_FSR_URL + "amd_fidelityfx_loader_dx12.dll",
        "e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb", 39184,
        "amd_fidelityfx_loader_dx12.dll",
        {"owner": "Advanced Micro Devices, Inc.",
         "version": AMD_FSR_SDK_VER,
         "repo": "github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK",
         "license": "Kits/FidelityFX/docs/license.md in that repository (release v%s)" % AMD_FSR_SDK_VER}),
    "amd-fsr-upscaler-dx12-windows": (
        _AMD_FSR_URL + "amd_fidelityfx_upscaler_dx12.dll",
        "aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace", 57664272,
        "amd_fidelityfx_upscaler_dx12.dll",
        {"owner": "Advanced Micro Devices, Inc.",
         "version": AMD_FSR_SDK_VER,
         "repo": "github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK",
         "license": "Kits/FidelityFX/docs/license.md in that repository (release v%s)" % AMD_FSR_SDK_VER}),
    "amd-fsr-upscaler-windows": (
        _AMD_FSR_URL + "amd_fidelityfx_upscaler_vk.dll",
        "4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7", 36135696,
        "amd_fidelityfx_upscaler_vk.dll",
        {"owner": "Advanced Micro Devices, Inc.",
         "version": AMD_FSR_SDK_VER,
         "repo": "github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK",
         "license": "Kits/FidelityFX/docs/license.md in that repository (release v%s)" % AMD_FSR_SDK_VER}),
}


class ToolchainError(Exception):
    pass


def cache_dir():
    if os.name == "nt":
        base = os.environ.get("LOCALAPPDATA") or os.path.expanduser("~")
    else:
        base = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(base, "vf4ft-builder")


def _download(url, dest, sha256, size, log):
    h = hashlib.sha256()
    log("downloading %s (%d MB)" % (url.rsplit("/", 1)[1], size // 1000000))
    req = urllib.request.Request(url, headers={"User-Agent": "vf4ft-builder"})
    done, step = 0, 0
    with urllib.request.urlopen(req, timeout=60) as r, open(dest + ".part", "wb") as f:
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b)
            h.update(b)
            done += len(b)
            if size and hasattr(log, "pct"):
                log.pct(min(100, 100 * done / size))
            if size and done * 10 // size > step:
                step = done * 10 // size
                log("  %d%%" % min(100, step * 10))
    if h.hexdigest() != sha256:
        os.remove(dest + ".part")
        raise ToolchainError("%s: SHA-256 %s, not the pinned %s (download damaged or changed)"
                             % (url, h.hexdigest(), sha256))
    os.replace(dest + ".part", dest)


def fetch(name, log=print, cache=None):
    """The folder `name` is unpacked in (downloaded and checked the first time)."""
    url, sha256, size = PINS[name]
    cache = cache or cache_dir()
    target = os.path.join(cache, name)
    stamp = os.path.join(target, ".vf4ft-sha256")
    if os.path.isfile(stamp) and open(stamp).read().strip() == sha256:
        return target
    os.makedirs(cache, exist_ok=True)
    archive = os.path.join(cache, url.rsplit("/", 1)[1])
    if not (os.path.isfile(archive) and _sha256(archive) == sha256):
        try:
            _download(url, archive, sha256, size, log)
        except OSError as e:
            raise ToolchainError("cannot download %s: %s" % (url, e))
    log("unpacking %s" % os.path.basename(archive))
    tmp = target + ".part"
    shutil.rmtree(tmp, ignore_errors=True)
    shutil.rmtree(target, ignore_errors=True)
    os.makedirs(tmp)
    if archive.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(tmp)
    else:
        with tarfile.open(archive) as t:
            t.extractall(tmp, filter="data")
    # one top folder in each archive: lift its contents up
    tops = os.listdir(tmp)
    inner = os.path.join(tmp, tops[0]) if len(tops) == 1 and os.path.isdir(os.path.join(tmp, tops[0])) else tmp
    os.replace(inner, target) if inner != tmp else os.replace(tmp, target)
    shutil.rmtree(tmp, ignore_errors=True)
    with open(stamp, "w") as f:
        f.write(sha256 + "\n")
    os.remove(archive)
    return target


def fetch_file(name, log=print, cache=None, url=None):
    """The folder the single file `name` lies in, under its own name (downloaded and checked the first time).
    url: another address for the same file (a test's: the SHA-256 is the pinned one all the same)."""
    pinned, sha256, size, filename, _ = FILES[name]
    cache = cache or cache_dir()
    target = os.path.join(cache, name)
    dest = os.path.join(target, filename)
    stamp = os.path.join(target, ".vf4ft-sha256")
    if os.path.isfile(stamp) and open(stamp).read().strip() == sha256 and os.path.isfile(dest) and os.path.getsize(dest) == size:
        return target
    os.makedirs(target, exist_ok=True)
    if not (os.path.isfile(dest) and _sha256(dest) == sha256):
        try:
            _download(url or pinned, dest, sha256, size, log)
        except OSError as e:
            raise ToolchainError("cannot download %s: %s" % (url or pinned, e))
    with open(stamp, "w") as f:
        f.write(sha256 + "\n")
    return target


def _sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 22), b""):
            h.update(b)
    return h.hexdigest()


class Toolchain:
    """What a build needs: the compiler command, its flags for SDL3, the
    link flags, and the files to install beside the program."""

    def __init__(self, target, log=print, cache=None):
        self.target = target
        if target == "windows":
            host = "windows" if os.name == "nt" else "linux"
            if host == "linux" and platform.machine().lower() not in ("x86_64", "amd64"):
                raise ToolchainError("the Windows build needs an x86-64 Linux or Windows machine")
            llvm = fetch("llvm-mingw-" + host, log, cache)
            sdl = os.path.join(fetch("sdl3-mingw", log, cache), "x86_64-w64-mingw32")
            exe = ".exe" if os.name == "nt" else ""
            self.cc = [os.path.join(llvm, "bin", "x86_64-w64-mingw32-clang" + exe)]
            self.sdl_cflags = ["-I" + os.path.join(sdl, "include")]
            self.link = ["-mwindows", "-static", os.path.join(sdl, "lib", "libSDL3.dll.a"), "-lm", "-lpthread",
                         "-lws2_32",       # Windows' own sockets (the two-PC game, runtime/host/udp.c)
                         "-lbcrypt",       # and its random numbers (BCryptGenRandom, runtime/host/secure.c)
                         "-ld3d12", "-ldxgi", "-ldxguid"]  # DirectX 12, for its ray tracing (runtime/host/rt_dx12.c)
            self.program = "vf4ft.exe"
            self.extra_files = [os.path.join(sdl, "bin", "SDL3.dll")]
        elif target == "linux":
            cc = os.environ.get("CC") or shutil.which("clang") or shutil.which("cc") or shutil.which("gcc")
            if not cc:
                raise ToolchainError("the native Linux build needs a C compiler: install clang "
                                     "(Arch: sudo pacman -S clang sdl3; Debian/Ubuntu: sudo apt install clang libsdl3-dev)")
            self.cc = [cc]
            # A native Linux release brings SDL3 with it (docs/design.md section 124): libSDL3.so.0 beside the
            # launcher and its headers in sdl3/include. The game is then built against that one and takes a
            # copy beside it, and the PC needs no SDL3 of its own. Without it (a repository, or a release
            # packaged without one): the system's, by pkg-config
            rel = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
            own_lib = os.path.join(rel, "libSDL3.so.0")
            own_inc = os.path.join(rel, "sdl3", "include")
            self.sdl_own = os.path.isfile(own_lib) and os.path.isfile(os.path.join(own_inc, "SDL3", "SDL.h"))
            pc = None if self.sdl_own else shutil.which("pkg-config") or shutil.which("pkgconf")
            flags = ["-I" + own_inc, own_lib, "-Wl,-rpath,$ORIGIN"] if self.sdl_own else None
            if self.sdl_own:
                log("SDL3: the release's own (%s)" % own_lib)
            if pc:
                r = subprocess.run([pc, "--cflags", "--libs", "sdl3"], capture_output=True, text=True)
                if r.returncode == 0:
                    flags = r.stdout.split()
            if flags is None:
                raise ToolchainError("the native Linux build needs SDL3 3.4 or later and its headers "
                                     "(Arch: sudo pacman -S sdl3 pkgconf; Debian/Ubuntu: sudo apt install libsdl3-dev pkg-config)")
            self.sdl_cflags = [f for f in flags if f.startswith(("-I", "-D"))]
            self.link = [f for f in flags if not f.startswith(("-I", "-D"))] + ["-lm", "-lpthread", "-ldl"]
            self.program = "vf4ft"
            self.extra_files = [own_lib] if self.sdl_own else []
        else:
            raise ToolchainError("unknown target %s" % target)
        try:
            v = subprocess.run(self.cc + ["--version"], capture_output=True, text=True, timeout=60)
        except OSError as e:
            raise ToolchainError("cannot run the compiler %s: %s" % (self.cc[0], e))
        self.version = (v.stdout.splitlines() or ["?"])[0]


if __name__ == "__main__":
    t = Toolchain(sys.argv[1] if len(sys.argv) > 1 else "windows")
    print(t.cc, t.version)
