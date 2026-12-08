"""Writes the TIFF fixtures in this directory and prints each one's expected decode as C rows for
tests/test_tiff.c: the SHA-256 of its shown samples (colours then alpha, 16-bit big-endian, grey
dark at zero, alpha straight) and of its straight 8-bit RGBA. The files are made by ImageMagick
from raw samples this script chooses, so the expected samples are those samples, not another
decoder's output; Pillow (libtiff) then reads each 8-bit file back as an independent check that
the file holds them. Two forms ImageMagick does not write exactly are written here by TIFF 6.0's
rules: associated alpha (stored premultiplied, so the expected straight samples follow by rule)
in both byte orders, RGB carrying an ICC profile (Display P3's colorants) and CMYK carrying a
stand-in press profile, each in tag 34675. Run with python3 -I from the repository root;
the fixtures are committed, so this runs only to change them. ImageMagick leaves a tile's padding
past the picture unset, so a tiled file's bytes (not its samples) differ from run to run: the
file digests printed are those of the files written. Needs ImageMagick 7 (`magick`) and
Pillow."""

import hashlib
import io
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WIDTH, HEIGHT = 13, 9


def samples(channels, depth, seed):
    """Row-major interleaved samples covering zero, full and values between."""
    full = (1 << depth) - 1
    out = []
    for y in range(HEIGHT):
        for x in range(WIDTH):
            for c in range(channels):
                v = (x * 37 + y * 101 + c * 53 + seed * 17) * (2654435761 if depth == 16 else 1)
                v = v % (full + 1)
                if (x + y + c) % 11 == 0:
                    v = 0
                if (x * 3 + y + c) % 13 == 0:
                    v = full
                out.append(v)
    return out


def pack(values, depth, big=True):
    if depth == 8:
        return bytes(values)
    return b"".join(struct.pack(">H" if big else "<H", v) for v in values)


def to8(v, depth):
    return v if depth == 8 else (v * 255 + 32767) // 65535


def rgba(shown, colours, alpha, depth):
    """Straight 8-bit RGBA by tiff.h's rule."""
    step = colours + alpha
    out = bytearray()
    for i in range(0, len(shown), step):
        v = [to8(s, depth) for s in shown[i : i + step]]
        if colours == 4:
            k = 255 - v[3]
            out += bytes(((255 - c) * k + 127) // 255 for c in v[:3])
        elif colours == 1:
            out += bytes([v[0]] * 3)
        else:
            out += bytes(v[:3])
        out.append(v[colours] if alpha else 255)
    return bytes(out)


RAW = {1: "gray", 2: "graya", 3: "rgb", 4: "rgba"}
MODES = {(1, 0): "L", (3, 0): "RGB", (3, 1): "RGBA", (4, 0): "CMYK"}


def magick(name, colours, alpha, depth, options, seed, pages=1):
    channels = colours + alpha
    kind = ("cmyka" if alpha else "cmyk") if colours == 4 else RAW[channels]
    values = samples(channels, depth, seed)
    raw = pack(values, depth)
    inputs = []
    for page in range(pages):
        page_raw = raw if page == 0 else pack(samples(channels, depth, seed + 7), depth)
        path = HERE / f".{name}.{page}.raw"
        path.write_bytes(page_raw)
        inputs += [f"{kind}:{path}"]
    args = ["magick", "-size", f"{WIDTH}x{HEIGHT}", "-depth", str(depth), "-endian", "MSB"]
    args += inputs + options
    if alpha:
        args += ["-define", "tiff:alpha=unassociated"]
    args.append(str(HERE / name))
    subprocess.run(args, check=True)
    if "oriented" in name:
        # EXIF's orientation 6 (turned a quarter clockwise to show), set by exiv2 in IFD0.
        subprocess.run(
            ["exiv2", "-q", "-M", "set Exif.Image.Orientation 6", str(HERE / name)], check=True
        )
    for page in range(pages):
        (HERE / f".{name}.{page}.raw").unlink()
    return values


def ifd_tiff(width, height, entries, data, big):
    """A one-strip TIFF: header, the strip, then IFD0 with `entries` (tag, type, values)."""
    e = ">" if big else "<"
    head = (b"MM" if big else b"II") + struct.pack(e + "HI", 42, 0)
    body = bytearray(head) + data
    extra = bytearray()
    rows = []
    entries = sorted(entries + [(273, 4, [8]), (279, 4, [len(data)])])
    ifd = len(body)
    out_of_line = ifd + 2 + 12 * len(entries) + 4
    for tag, kind, vals in entries:
        if kind == 7:  # UNDEFINED: the bytes as they are.
            payload, count = vals, len(vals)
        else:
            payload = b"".join(
                struct.pack(
                    e + ("H" if kind == 3 else "I" if kind == 4 else "II"),
                    *(v if kind == 5 else (v,)),
                )
                for v in vals
            )
            count = len(vals)
        if len(payload) <= 4:
            field = payload.ljust(4, b"\0")
        else:
            field = struct.pack(e + "I", out_of_line + len(extra))
            extra += payload
        rows.append(struct.pack(e + "HHI", tag, kind, count) + field)
    body[4:8] = struct.pack(e + "I", ifd)
    body += struct.pack(e + "H", len(entries)) + b"".join(rows) + struct.pack(e + "I", 0) + extra
    return bytes(body)


def display_profile():
    """An ICC v2.1 RGB display profile with Display P3's colorants (D50-adapted, s15Fixed16) and
    sRGB's curve as parameters, as tests/test_jpeg.c makes it: not sRGB, so PDF carries it."""
    colorants = ((33771, 15810, -72), (19050, 45216, 2752), (8601, 4510, 47076))
    tags = []
    data = bytearray()
    at = 132 + 12 * 6
    for name, xyz in zip((b"rXYZ", b"gXYZ", b"bXYZ"), colorants):
        tags.append((name, at + len(data), 20))
        data += b"XYZ \0\0\0\0" + struct.pack(">3i", *xyz)
    curve = at + len(data)
    data += b"para\0\0\0\0" + struct.pack(">HH5i", 3, 0, 157286, 62119, 3417, 5072, 2651)
    for name in (b"rTRC", b"gTRC", b"bTRC"):
        tags.append((name, curve, 32))
    size = at + len(data)
    head = bytearray(128)
    head[0:4] = struct.pack(">I", size)
    head[8:12] = struct.pack(">I", 0x02100000)
    head[12:24] = b"mntrRGB XYZ "
    head[36:40] = b"acsp"
    table = struct.pack(">I", len(tags)) + b"".join(
        name + struct.pack(">II", offset, length) for name, offset, length in tags
    )
    return bytes(head + table + data)


def profiled(name):
    """RGB, 8 bits, uncompressed, little-endian, carrying display_profile() in tag 34675."""
    shown = samples(3, 8, 15)
    entries = [
        (256, 3, [WIDTH]),
        (257, 3, [HEIGHT]),
        (258, 3, [8, 8, 8]),
        (259, 3, [1]),
        (262, 3, [2]),
        (277, 3, [3]),
        (278, 3, [HEIGHT]),
        (34675, 7, display_profile()),
    ]
    (HERE / name).write_bytes(ifd_tiff(WIDTH, HEIGHT, entries, bytes(shown), False))
    return shown


def press_profile():
    """A stand-in ICC v2.1 output profile for CMYK samples to Lab, header and an empty tag table:
    what PDF carries as /ICCBased of four components and a PNG preview has no place for."""
    head = bytearray(132)
    head[0:4] = struct.pack(">I", len(head))
    head[8:12] = struct.pack(">I", 0x02100000)
    head[12:24] = b"prtrCMYKLab "
    head[36:40] = b"acsp"
    return bytes(head)


def press(name):
    """CMYK, 8 bits, uncompressed, little-endian, carrying press_profile() in tag 34675."""
    shown = samples(4, 8, 16)
    entries = [
        (256, 3, [WIDTH]),
        (257, 3, [HEIGHT]),
        (258, 3, [8, 8, 8, 8]),
        (259, 3, [1]),
        (262, 3, [5]),
        (277, 3, [4]),
        (278, 3, [HEIGHT]),
        (34675, 7, press_profile()),
    ]
    (HERE / name).write_bytes(ifd_tiff(WIDTH, HEIGHT, entries, bytes(shown), False))
    return shown


def associated(name, big):
    """RGB plus associated alpha, 8 bits, uncompressed: stored colour = round(c * a / 255)."""
    straight = samples(4, 8, 5)
    stored = []
    for i in range(0, len(straight), 4):
        r, g, b, a = straight[i : i + 4]
        stored += [(c * a + 127) // 255 for c in (r, g, b)] + [a]
    shown = []
    for i in range(0, len(stored), 4):
        a = stored[i + 3]
        shown += [min(255, (c * 255 + a // 2) // a) if a else 0 for c in stored[i : i + 3]] + [a]
    entries = [
        (256, 3, [WIDTH]),
        (257, 3, [HEIGHT]),
        (258, 3, [8, 8, 8, 8]),
        (259, 3, [1]),
        (262, 3, [2]),
        (277, 3, [4]),
        (278, 3, [HEIGHT]),
        (284, 3, [1]),
        (338, 3, [1]),
        (282, 5, [(300, 1)]),
        (283, 5, [(150, 1)]),
        (296, 3, [2]),
        (274, 3, [6]),
    ]
    (HERE / name).write_bytes(ifd_tiff(WIDTH, HEIGHT, entries, bytes(stored), big))
    return shown


def digest(b):
    return hashlib.sha256(b).hexdigest()


# name, colours, alpha, depth, options, seed, pages
FORMS = [
    (
        "grey8-none.tif",
        1,
        0,
        8,
        ["-compress", "None", "-define", "tiff:rows-per-strip=4", "-define", "tiff:endian=lsb"],
        1,
        1,
    ),
    (
        "grey8-white-packbits.tif",
        1,
        0,
        8,
        [
            "-compress",
            "RLE",
            "-define",
            "tiff:photometric=min-is-white",
            "-define",
            "tiff:endian=msb",
        ],
        2,
        1,
    ),
    (
        "grey16-lzw-predictor.tif",
        1,
        0,
        16,
        ["-compress", "LZW", "-define", "tiff:predictor=2", "-define", "tiff:endian=msb"],
        3,
        1,
    ),
    (
        "rgb8-lzw.tif",
        3,
        0,
        8,
        [
            "-compress",
            "LZW",
            "-define",
            "tiff:predictor=1",
            "-define",
            "tiff:rows-per-strip=2",
            "-define",
            "tiff:endian=lsb",
        ],
        4,
        1,
    ),
    (
        "rgb8-lzw-predictor-tiles.tif",
        3,
        0,
        8,
        [
            "-compress",
            "LZW",
            "-define",
            "tiff:predictor=2",
            "-define",
            "tiff:tile-geometry=16x16",
            "-define",
            "tiff:endian=lsb",
        ],
        5,
        1,
    ),
    (
        "rgb16-deflate-predictor.tif",
        3,
        0,
        16,
        ["-compress", "Zip", "-define", "tiff:predictor=2", "-define", "tiff:endian=lsb"],
        6,
        1,
    ),
    (
        "rgb16-deflate-planar.tif",
        3,
        0,
        16,
        [
            "-compress",
            "Zip",
            "-interlace",
            "plane",
            "-define",
            "tiff:rows-per-strip=3",
            "-define",
            "tiff:endian=msb",
        ],
        7,
        1,
    ),
    ("rgba8-deflate.tif", 3, 1, 8, ["-compress", "Zip", "-define", "tiff:endian=lsb"], 8, 1),
    (
        "rgba16-packbits-tiles.tif",
        3,
        1,
        16,
        ["-compress", "RLE", "-define", "tiff:tile-geometry=16x16", "-define", "tiff:endian=msb"],
        9,
        1,
    ),
    ("cmyk8-lzw.tif", 4, 0, 8, ["-compress", "LZW", "-define", "tiff:endian=lsb"], 10, 1),
    (
        "cmyk16-none.tif",
        4,
        0,
        16,
        ["-compress", "None", "-define", "tiff:rows-per-strip=5", "-define", "tiff:endian=msb"],
        11,
        1,
    ),
    (
        "rgba8-lzw-planar-tiles.tif",
        3,
        1,
        8,
        [
            "-compress",
            "LZW",
            "-interlace",
            "plane",
            "-define",
            "tiff:tile-geometry=16x16",
            "-define",
            "tiff:endian=lsb",
        ],
        14,
        1,
    ),
    ("grey8-two-pages.tif", 1, 0, 8, ["-compress", "LZW", "-define", "tiff:endian=lsb"], 12, 2),
    (
        "rgb8-oriented.tif",
        3,
        0,
        8,
        [
            "-compress",
            "Zip",
            "-density",
            "300x150",
            "-units",
            "PixelsPerInch",
            "-define",
            "tiff:endian=lsb",
        ],
        13,
        1,
    ),
]

# Files this profile refuses, made by the same tool: name, ImageMagick arguments.
REFUSED = [
    ("refused-jpeg.tif", ["rgb:{raw}", "-compress", "JPEG"], 3),
    (
        "refused-group4.tif",
        ["rgb:{raw}", "-threshold", "50%", "-type", "bilevel", "-compress", "Group4"],
        3,
    ),
    (
        "refused-palette.tif",
        ["rgb:{raw}", "-colors", "5", "-type", "Palette", "-compress", "LZW"],
        3,
    ),
    (
        "refused-float.tif",
        [
            "rgb:{raw}",
            "-define",
            "quantum:format=floating-point",
            "-depth",
            "32",
            "-compress",
            "Zip",
        ],
        3,
    ),
    ("refused-bilevel.tif", ["rgb:{raw}", "-monochrome", "-depth", "1", "-compress", "None"], 3),
]


def main():
    rows = []
    for name, colours, alpha, depth, options, seed, pages in FORMS:
        values = magick(name, colours, alpha, depth, options, seed, pages)
        shown = values
        if "tiff:photometric=min-is-white" in options:
            # ImageMagick stores the samples given under min-is-white: shown, they are inverted.
            shown = [(1 << depth) - 1 - v for v in values]
        data = (HERE / name).read_bytes()
        check(name, data, shown, colours, alpha, depth)
        rows.append(
            (
                name,
                colours,
                alpha,
                depth,
                digest(pack(shown, depth)),
                digest(rgba(shown, colours, alpha, depth)),
            )
        )
    for name, big in (("rgba8-associated.tif", False), ("rgba8-associated-msb.tif", True)):
        shown = associated(name, big)
        rows.append((name, 3, 1, 8, digest(pack(shown, 8)), digest(rgba(shown, 3, 1, 8))))
    shown = profiled("rgb8-profile.tif")
    rows.append(("rgb8-profile.tif", 3, 0, 8, digest(pack(shown, 8)), digest(rgba(shown, 3, 0, 8))))
    shown = press("cmyk8-profile.tif")
    rows.append(
        ("cmyk8-profile.tif", 4, 0, 8, digest(pack(shown, 8)), digest(rgba(shown, 4, 0, 8)))
    )
    for name, args, channels in REFUSED:
        raw = HERE / ".refused.raw"
        raw.write_bytes(pack(samples(channels, 8, 20), 8))
        cmd = ["magick", "-size", f"{WIDTH}x{HEIGHT}", "-depth", "8"]
        cmd += [a.format(raw=raw) for a in args] + [str(HERE / name)]
        subprocess.run(cmd, check=True)
        raw.unlink()
    for name, colours, alpha, depth, shown, pixels in rows:
        print(f'    {{"{name}", {colours}, {"true" if alpha else "false"}, {depth},')
        print(f'     "{digest((HERE / name).read_bytes())}",')
        print(f'     "{shown}",')
        print(f'     "{pixels}"}},')


def check(name, data, values, colours, alpha, depth):
    """Pillow (libtiff) reads an 8-bit file's first page to the samples given."""
    from PIL import Image

    mode = MODES.get((colours, alpha))
    if depth != 8 or mode is None:
        return
    with Image.open(io.BytesIO(data)) as image:
        image.load()
        if image.size != (WIDTH, HEIGHT):
            # Pillow's libtiff route shows orientation 6 turned: turned back, the stored samples.
            image = image.transpose(Image.Transpose.ROTATE_90)
        got = image.convert(mode).tobytes() if image.mode != mode else image.tobytes()
    if got != bytes(values):
        sys.exit(f"{name}: Pillow reads other samples")


if __name__ == "__main__":
    main()
