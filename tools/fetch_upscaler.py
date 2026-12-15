#!/usr/bin/env python3
"""Fetches an upscaler's files for a built game (docs/design.md, sections 122, 127
and 128): NVIDIA's model for DLSS Super Resolution, or AMD's libraries for FSR (the Vulkan renderer's two and the DirectX 12 renderer's two).
The files are their makers', under their makers' licenses, and no part of this
project or of its releases: they are downloaded from the maker's own repository,
and only when the player has asked for them after being told what they are. The
launcher runs this with the release's own Python; the game looks for the files in
<game folder>/nvidia-dlss/ or <game folder>/amd-fsr/.

Every command takes --kind dlss (the default) or --kind fsr.

  python -I tools/fetch_upscaler.py info [--kind K]
      what the player is told before anything is fetched, one "@info KEY TEXT"
      line each: file (the names, " + " between), size (bytes, all of them),
      sha256 (of the largest: what "have" goes by), owner, version, repo, license
      (the last two addresses without "https://"). The launcher's note is made from
      these: tools/vf4build/toolchain.py's FILES is the one place they are written.

  python -I tools/fetch_upscaler.py have <game folder> [--kind K]
      "@have yes" when the files are in place and are the pinned ones, "@have old"
      when another version is there, "@have no"

  python -I tools/fetch_upscaler.py fetch <game folder> [--kind K] [--launcher]
      downloads them into the builder's cache (once), checks each against its
      pinned SHA-256 and puts them into the game's folder for them, in the place of
      any other version there. Progress as the builder's ("@stage N OF TEXT",
      "@pct P"), then "@fetched". With --launcher, standard input closing cancels
      it (exit code 3).

  python -I tools/fetch_upscaler.py remove <game folder> [--kind K]
      takes them out of the game folder again (the cache keeps its copy)

Errors are "error: ..." lines (exit code 1). DLSS: the Linux and the Windows game;
FSR: the Windows game (AMD has no such library for Linux).
VF4FT_UPSCALER_URL sets another address (tests: a local copy; the SHA-256 checked is
the pinned one all the same): the file's own for DLSS, the folder's for FSR.
"""
import os
import shutil
import sys
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vf4build import toolchain  # noqa: E402

WINDOWS = os.name == "nt"       # which game this builder builds (also under Wine or Proton)
# kind: the folder in the game folder (runtime/host/main.c looks there), the pinned files (the largest last),
# and what an older version's files start with
KINDS = {
    "dlss": ("nvidia-dlss", ["nvidia-dlss-windows" if WINDOWS else "nvidia-dlss-linux"], ("libnvidia-ngx-dlss.so", "nvngx_dlss")),
    # (section 173: the Vulkan renderer's pair and the DirectX 12 renderer's; the folder's mark is the last one's)
    "fsr": ("amd-fsr", ["amd-fsr-loader-windows", "amd-fsr-upscaler-windows", "amd-fsr-loader-dx12-windows",
                        "amd-fsr-upscaler-dx12-windows"], ("amd_fidelityfx_",)),
}


def facts(kind):
    """(folder, [(name, sha256, size, filename)], about, old prefixes)"""
    folder, names, old = KINDS[kind]
    files = [(n, toolchain.FILES[n][1], toolchain.FILES[n][2], toolchain.FILES[n][3]) for n in names]
    return folder, files, toolchain.FILES[names[-1]][4], old


def have(game, kind):
    folder, files, _, _ = facts(kind)
    stamp = os.path.join(game, folder, ".vf4ft-sha256")
    if not (os.path.isfile(stamp) and open(stamp).read().strip() == files[-1][1]):
        return False
    return all(os.path.isfile(os.path.join(game, folder, f)) and os.path.getsize(os.path.join(game, folder, f)) == size
               for _, _, size, f in files)


class Log:
    """The builder's progress lines."""

    def __call__(self, text):
        print(text, flush=True)

    def pct(self, p):
        print("@pct %d" % p, flush=True)


def main(argv):
    kind = "dlss"
    if "--kind" in argv:
        i = argv.index("--kind")
        if i + 1 >= len(argv) or argv[i + 1] not in KINDS:
            print("error: --kind takes dlss or fsr")
            return 2
        kind = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    folder, files, about, old = facts(kind)
    whose = "AMD" if kind == "fsr" else "NVIDIA"
    if len(argv) >= 1 and argv[0] == "info":
        print("@info file %s" % " + ".join(f for _, _, _, f in files))
        print("@info size %d" % sum(size for _, _, size, _ in files))
        print("@info sha256 %s" % files[-1][1])
        for k in ("owner", "version", "repo", "license"):
            print("@info %s %s" % (k, about[k]))
        return 0
    if len(argv) < 2 or argv[0] not in ("have", "fetch", "remove"):
        print(__doc__)
        return 2
    game = os.path.abspath(argv[1])
    if not os.path.isdir(game):
        print("error: no game folder at %s" % game)
        return 1
    if argv[0] == "have":
        print("@have %s" % ("yes" if have(game, kind) else "old" if os.path.isfile(os.path.join(game, folder, ".vf4ft-sha256")) else "no"))
        return 0
    if argv[0] == "remove":
        shutil.rmtree(os.path.join(game, folder), ignore_errors=True)
        print("@removed")
        return 0
    if kind == "fsr" and not WINDOWS and not os.environ.get("VF4FT_UPSCALER_ANY"):     # (the variable: a test's)
        print("error: AMD's FSR is in the Windows game only: AMD has no such library for Linux")
        return 1
    if not (sys.platform.startswith("linux") or WINDOWS):
        print("error: the upscalers are in the Linux and Windows games only")
        return 1
    if "--launcher" in argv[2:]:
        # the launcher closes our standard input to cancel
        def watch():
            sys.stdin.read()
            os._exit(3)
        threading.Thread(target=watch, daemon=True).start()
    log = Log()
    other = os.environ.get("VF4FT_UPSCALER_URL")
    try:
        got = []
        for k, (name, _, _, filename) in enumerate(files):
            print("@stage %d %d Downloading %s's %s" % (k + 1, len(files) + 1, whose, "file" if len(files) == 1 else filename), flush=True)
            url = other if other and len(files) == 1 else other.rstrip("/") + "/" + filename if other else None
            got.append((toolchain.fetch_file(name, log=log, url=url), filename))
        print("@stage %d %d Putting %s beside the game" % (len(files) + 1, len(files) + 1, "it" if len(files) == 1 else "them"), flush=True)
        dest = os.path.join(game, folder)
        os.makedirs(dest, exist_ok=True)
        stamp = os.path.join(dest, ".vf4ft-sha256")
        if os.path.isfile(stamp):
            os.remove(stamp)        # (not the pinned set until all of it is in place)
        for src, filename in got:
            tmp = os.path.join(dest, filename + ".part")
            shutil.copyfile(os.path.join(src, filename), tmp)
            os.replace(tmp, os.path.join(dest, filename))
        # one version in the folder: another's files go (the maker's library would be left to choose)
        keep = {f for _, f in got}
        for o in os.listdir(dest):
            if o not in keep and o.startswith(old) and not o.endswith(".part"):
                os.remove(os.path.join(dest, o))
                print("removed the older %s" % o, flush=True)
        with open(stamp, "w") as f:
            f.write(files[-1][1] + "\n")
    except (toolchain.ToolchainError, OSError) as e:
        print("error: %s" % e)
        return 1
    print("@fetched", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
