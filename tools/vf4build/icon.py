"""A Windows icon file from the game's own picture (docs/design.md section 123).

The game's icon is a picture the game draws of itself on the player's PC (vf4ft
--art-icon: steam-art/icon.png, 256 x 256). Nothing of it is in this project or in
a release. For the Windows program the builder makes an .ico of it, in the sizes
Windows shows (16 to 256), and a compiled resource the linker takes.

Only what that needs: a reader for the PNG files the game writes (8 bits a channel,
RGB or RGBA, not interlaced), an area average for the smaller sizes, a PNG writer,
and the .ico container, whose pictures may be PNG files (Windows Vista and later).
"""
import os
import struct
import zlib

SIZES = (16, 24, 32, 48, 64, 128, 256)


class IconError(Exception):
    pass


def read_png(path):
    """(width, height, rows of RGBA bytes)."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise IconError("%s is not a PNG file" % path)
    at, idat, head = 8, [], None
    while at + 8 <= len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + n]
        at += 12 + n
        if kind == b"IHDR":
            head = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat.append(body)
        elif kind == b"IEND":
            break
    if not head:
        raise IconError("%s has no header" % path)
    w, h, depth, color, _, _, interlace = head
    if depth != 8 or color not in (2, 6) or interlace:
        raise IconError("%s: only 8-bit RGB or RGBA PNG files without interlace are read" % path)
    bpp = 3 if color == 2 else 4
    raw = zlib.decompress(b"".join(idat))
    stride = w * bpp
    rows, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
            elif f != 0:
                raise IconError("%s: a line's filter %d is not a PNG one" % (path, f))
        prev = line
        if bpp == 3:
            out = bytearray(w * 4)
            out[0::4], out[1::4], out[2::4] = line[0::3], line[1::3], line[2::3]
            out[3::4] = b"\xff" * w
            line = out
        rows.append(bytes(line))
    return w, h, rows


def smaller(w, h, rows, size):
    """size x size from w x h: each pixel the mean of the area it covers."""
    out = []
    for y in range(size):
        y0, y1 = y * h // size, max((y + 1) * h // size, y * h // size + 1)
        line = bytearray(size * 4)
        for x in range(size):
            x0, x1 = x * w // size, max((x + 1) * w // size, x * w // size + 1)
            n = (y1 - y0) * (x1 - x0)
            for c in range(4):
                line[x * 4 + c] = (sum(sum(rows[yy][xx * 4 + c] for xx in range(x0, x1)) for yy in range(y0, y1)) + n // 2) // n
        out.append(bytes(line))
    return out


def png_bytes(size, rows):
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    raw = b"".join(b"\x00" + r for r in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def write_ico(png_path, ico_path):
    """An .ico of SIZES from a square PNG."""
    w, h, rows = read_png(png_path)
    if w != h or w < 16:
        raise IconError("%s is %d x %d: a square picture of 16 pixels or more is wanted" % (png_path, w, h))
    pics = [(s, png_bytes(s, rows if s == w else smaller(w, h, rows, s))) for s in SIZES if s <= w]
    at = 6 + 16 * len(pics)
    head = struct.pack("<HHH", 0, 1, len(pics))
    body = b""
    for s, p in pics:
        head += struct.pack("<BBBBHHII", s & 255, s & 255, 0, 0, 1, 32, len(p), at + len(body))
        body += p
    with open(ico_path, "wb") as f:
        f.write(head + body)
    return [s for s, _ in pics]


def resource(png_path, work, windres, run):
    """The object file a Windows link takes for the program's icon; None with why when it cannot be made.
    windres: the compiler's own resource compiler; run: vf4build.proc.run."""
    ico = os.path.join(work, "vf4ft.ico")
    rc = os.path.join(work, "vf4ft.rc")
    obj = os.path.join(work, "vf4ft-icon.o")
    try:
        write_ico(png_path, ico)
    except (IconError, OSError, zlib.error, struct.error) as e:
        return None, str(e)
    with open(rc, "w") as f:
        # (the first icon of a program is the one Windows shows for its file; forward slashes: windres on any host)
        f.write('1 ICON "%s"\n' % ico.replace("\\", "/"))
    r = run([windres, rc, "-O", "coff", "-o", obj])
    if r.returncode != 0 or not os.path.isfile(obj):
        return None, "the resource compiler: %s" % (r.stderr or r.stdout or "no object file").strip()[-400:]
    return obj, ""
