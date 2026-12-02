#!/usr/bin/env python3
"""Fetches NVIDIA's model for DLSS Super Resolution for a built game (docs/design.md,
section 122). The file is NVIDIA's, under NVIDIA's license, and no part of this
project or of its releases: it is downloaded from NVIDIA's own repository, and only
when the player has asked for it after being told what it is. The launcher runs
this with the release's own Python; the game looks for the file in
<game folder>/nvidia-dlss/.

  python -I tools/fetch_upscaler.py info
      what the player is told before anything is fetched, one "@info KEY TEXT"
      line each: file, size (bytes), sha256, owner, version, repo, license (the
      last two addresses without "https://"). The launcher's note is made from
      these: tools/vf4build/toolchain.py's FILES is the one place they are written.

  python -I tools/fetch_upscaler.py have <game folder>
      "@have yes" when the file is in place and is the pinned one, "@have old"
      when another version of it is there, "@have no"

  python -I tools/fetch_upscaler.py fetch <game folder> [--launcher]
      downloads it into the builder's cache (once), checks it against the pinned
      SHA-256 and puts it into <game folder>/nvidia-dlss/, in the place of any
      other version of it there (one model in the folder). Progress as the
      builder's ("@stage N OF TEXT", "@pct P"), then "@fetched". With --launcher,
      standard input closing cancels it (exit code 3).

  python -I tools/fetch_upscaler.py remove <game folder>
      takes it out of the game folder again (the cache keeps its copy)

Errors are "error: ..." lines (exit code 1). The Linux game's only so far.
VF4FT_UPSCALER_URL sets another address for the same file (tests: a local copy; the
SHA-256 checked is the pinned one all the same).
"""
import os
import shutil
import sys
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vf4build import toolchain  # noqa: E402

# which game this builder builds: the Windows one where Python is Windows' (also under Wine or Proton)
NAME = "nvidia-dlss-windows" if os.name == "nt" else "nvidia-dlss-linux"
FOLDER = "nvidia-dlss"          # in the game folder: the game looks here (runtime/host/main.c)


def place(game):
    return os.path.join(game, FOLDER, toolchain.FILES[NAME][3])


def have(game):
    _, sha256, size, _, _ = toolchain.FILES[NAME]
    p = place(game)
    stamp = os.path.join(game, FOLDER, ".vf4ft-sha256")
    return (os.path.isfile(p) and os.path.getsize(p) == size and os.path.isfile(stamp)
            and open(stamp).read().strip() == sha256)


class Log:
    """The builder's progress lines."""

    def __call__(self, text):
        print(text, flush=True)

    def pct(self, p):
        print("@pct %d" % p, flush=True)


def main(argv):
    if len(argv) >= 1 and argv[0] == "info":
        _, _, size, filename, about = toolchain.FILES[NAME]
        print("@info file %s" % filename)
        print("@info size %d" % size)
        print("@info sha256 %s" % toolchain.FILES[NAME][1])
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
        print("@have %s" % ("yes" if have(game) else "old" if os.path.isfile(os.path.join(game, FOLDER, ".vf4ft-sha256")) else "no"))
        return 0
    if argv[0] == "remove":
        shutil.rmtree(os.path.join(game, FOLDER), ignore_errors=True)
        print("@removed")
        return 0
    if not (sys.platform.startswith("linux") or os.name == "nt"):
        print("error: NVIDIA's upscaler is in the Linux and Windows games only")
        return 1
    if "--launcher" in argv[2:]:
        # the launcher closes our standard input to cancel
        def watch():
            sys.stdin.read()
            os._exit(3)
        threading.Thread(target=watch, daemon=True).start()
    log = Log()
    _, sha256, _, filename, _ = toolchain.FILES[NAME]
    try:
        print("@stage 1 2 Downloading NVIDIA's file", flush=True)
        folder = toolchain.fetch_file(NAME, log=log, url=os.environ.get("VF4FT_UPSCALER_URL"))
        print("@stage 2 2 Putting it beside the game", flush=True)
        dest = os.path.join(game, FOLDER)
        os.makedirs(dest, exist_ok=True)
        tmp = os.path.join(dest, filename + ".part")
        shutil.copyfile(os.path.join(folder, filename), tmp)
        os.replace(tmp, os.path.join(dest, filename))
        # one model in the folder: another version of it goes (NGX would be left to choose between them)
        for other in os.listdir(dest):
            if other != filename and other.startswith(("libnvidia-ngx-dlss.so", "nvngx_dlss")) and not other.endswith(".part"):
                os.remove(os.path.join(dest, other))
                print("removed the older %s" % other, flush=True)
        with open(os.path.join(dest, ".vf4ft-sha256"), "w") as f:
            f.write(sha256 + "\n")
    except (toolchain.ToolchainError, OSError) as e:
        print("error: %s" % e)
        return 1
    print("@fetched", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
