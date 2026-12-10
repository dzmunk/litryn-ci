#!/usr/bin/env python3
"""Generate the two ICC profiles Litryn ships, byte for byte from this file.

examples/resources/litryn-cmyk.icc
    A small CMYK output profile (ICC v2.4, class 'prtr', data space CMYK, PCS Lab) for the
    PDF/X-4 example and tests. It describes an ideal press, not a real one: paper is the D50
    white; cyan, magenta and yellow are block inks, each absorbing 93% of one third of the
    spectrum (the red, green or blue band of linear sRGB adapted to D50) and nothing else; black
    absorbs 98% of every band; inks multiply. Lab -> CMYK replaces grey by black: the black
    ink's band factor is the square root of the lightest band the colour needs (within what
    keeps each coloured ink between none and solid), then each coloured ink makes up its own
    band. There is no ink limit. A print shop's own profile
    replaces it (LIVE_PUBLISHING, "PDF/X-4").
src/srgb_profile.h
    IEC 61966-2-1 sRGB as an ICC v2.1 display profile (colorants Bradford-adapted to D50, the
    curve sampled at 1024 points), which PDF/X-4 output names for every sRGB colour and image.

--check compares both with the committed files (tools/validate.py modules runs it); --verify
also opens them with Pillow's ImageCms (littleCMS) and reports the round-trip error of RGB ->
CMYK -> RGB.
"""

import argparse
import math
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CMYK_PATH = ROOT / "examples/resources/litryn-cmyk.icc"
SRGB_PATH = ROOT / "src/srgb_profile.h"

D50 = (0.9642, 1.0, 0.8249)
D65 = (0.9505, 1.0, 1.0891)
# Linear sRGB to XYZ, Bradford-adapted to D50 (ICC's sRGB colorants), red's column first.
SRGB_D50 = (
    (0.4360747, 0.3850649, 0.1430804),
    (0.2225045, 0.7168786, 0.0606169),
    (0.0139322, 0.0971045, 0.7141733),
)
INK = 0.93  # Each coloured ink absorbs this share of its band.
BLACK = 0.98  # Black absorbs this share of every band.
DATE = (2026, 12, 1, 0, 0, 0)
COPYRIGHT = "Copyright 2026 the Litryn project; a print shop's own profile replaces it"


def s15(value):
    return struct.pack(">i", round(value * 65536))


def u16(value):
    return struct.pack(">H", max(0, min(65535, round(value))))


def text_description(text):
    """A v2 textDescriptionType: ASCII, then empty Unicode and ScriptCode descriptions."""
    ascii_text = text.encode("ascii") + b"\0"
    return (
        b"desc"
        + bytes(4)
        + struct.pack(">I", len(ascii_text))
        + ascii_text
        + struct.pack(">II", 0, 0)
        + struct.pack(">HB", 0, 0)
        + bytes(67)
    )


def text_type(text):
    return b"text" + bytes(4) + text.encode("ascii") + b"\0"


def xyz_type(xyz):
    return b"XYZ " + bytes(4) + b"".join(s15(v) for v in xyz)


def lut16(inputs, outputs, grid, table):
    """A lut16Type with identity matrix and curves: `table` gives each grid point's outputs
    (0..65535), the first input varying slowest."""
    head = b"mft2" + bytes(4) + bytes([inputs, outputs, grid, 0])
    head += b"".join(s15(1.0 if r == c else 0.0) for r in range(3) for c in range(3))
    head += struct.pack(">HH", 2, 2)
    curves = (u16(0) + u16(65535)) * inputs
    points = []
    for index in range(grid**inputs):
        at = []
        for _ in range(inputs):
            at.append(index % grid / (grid - 1))
            index //= grid
        points.extend(table(tuple(reversed(at))))
    return head + curves + b"".join(u16(v) for v in points) + (u16(0) + u16(65535)) * outputs


def lab_from_xyz(xyz):
    def f(t):
        return math.cbrt(t) if t > (6 / 29) ** 3 else t / (3 * (6 / 29) ** 2) + 4 / 29

    fx, fy, fz = (f(xyz[i] / D50[i]) for i in range(3))
    return 116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)


def xyz_from_lab(lab):
    def g(t):
        return t**3 if t > 6 / 29 else 3 * (6 / 29) ** 2 * (t - 4 / 29)

    fy = (lab[0] + 16) / 116
    return tuple(D50[i] * g(t) for i, t in enumerate((fy + lab[1] / 500, fy, fy - lab[2] / 200)))


def matrix_apply(m, v):
    return tuple(sum(m[r][c] * v[c] for c in range(3)) for r in range(3))


def inverse(m):
    (a, b, c), (d, e, f), (g, h, i) = m
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return (
        ((e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det),
        ((f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det),
        ((d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det),
    )


def press_lab(cmyk):
    """What the ideal press prints for ink shares c, m, y, k from 0 to 1."""
    c, m, y, k = cmyk
    black = 1 - BLACK * k
    bands = ((1 - INK * c) * black, (1 - INK * m) * black, (1 - INK * y) * black)
    return lab_from_xyz(matrix_apply(SRGB_D50, bands))


def press_cmyk(lab):
    """The inks for a Lab colour, grey replaced by black, out-of-gamut colours clipped."""
    bands = matrix_apply(inverse(SRGB_D50), xyz_from_lab(lab))
    bands = tuple(min(1.0, max(0.0, b)) for b in bands)
    # Black's factor: the square root of the lightest band, within what keeps every coloured
    # ink between none and solid (at least the lightest band, at most the darkest over 1 - INK).
    factor = max(min(math.sqrt(max(bands)), min(bands) / (1 - INK)), max(bands))
    k = min(1.0, (1 - factor) / BLACK)
    black = 1 - BLACK * k
    return tuple(min(1.0, max(0.0, (1 - b / black) / INK)) for b in bands) + (k,)


def lab_encoded(lab):
    """ICC v2's 16-bit Lab: L 0..100 as 0..0xFF00, a and b -128..127.996 as 0..0xFFFF."""
    return (lab[0] * 65280 / 100, (lab[1] + 128) * 256, (lab[2] + 128) * 256)


def lab_decoded(point):
    return (
        point[0] * 65535 * 100 / 65280,
        point[1] * 65535 / 256 - 128,
        point[2] * 65535 / 256 - 128,
    )


def delta_e(p, q):
    return math.dist(p, q)


def profile(kind, space, pcs, tags):
    """A v2 profile from (signature, data) pairs; equal data is stored once and shared."""
    table = b""
    data = b""
    stored = {}
    start = 128 + 4 + 12 * len(tags)
    for signature, body in tags:
        if body not in stored:
            stored[body] = start + len(data)
            data += body + bytes(-len(body) % 4)
        table += signature + struct.pack(">II", stored[body], len(body))
    size = start + len(data)
    header = (
        struct.pack(">I", size)
        + bytes(4)
        + struct.pack(">I", 0x02400000 if kind == b"prtr" else 0x02100000)
    )
    header += kind + space + pcs + struct.pack(">6H", *DATE) + b"acsp" + bytes(4)
    header += bytes(4 + 4 + 4 + 8) + struct.pack(">I", 0) + b"".join(s15(v) for v in D50)
    header += b"ltrn" + bytes(44)
    assert len(header) == 128
    return header + struct.pack(">I", len(tags)) + table + data


def build_cmyk():
    a2b = lut16(4, 3, 9, lambda at: lab_encoded(press_lab(at)))
    b2a = lut16(3, 4, 17, lambda at: tuple(v * 65535 for v in press_cmyk(lab_decoded(at))))

    def outside(at):
        lab = lab_decoded(at)
        return (0 if delta_e(press_lab(press_cmyk(lab)), lab) < 2 else 65535,)

    gamut = lut16(3, 1, 9, outside)
    return profile(
        b"prtr",
        b"CMYK",
        b"Lab ",
        [
            (b"desc", text_description("Litryn generated CMYK (ideal press)")),
            (b"cprt", text_type(COPYRIGHT)),
            (b"wtpt", xyz_type(D50)),
            (b"A2B0", a2b),
            (b"A2B1", a2b),
            (b"A2B2", a2b),
            (b"B2A0", b2a),
            (b"B2A1", b2a),
            (b"B2A2", b2a),
            (b"gamt", gamut),
        ],
    )


def srgb_curve(points):
    def value(x):
        return x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4

    return (
        b"curv"
        + bytes(4)
        + struct.pack(">I", points)
        + b"".join(u16(value(i / (points - 1)) * 65535) for i in range(points))
    )


def build_srgb():
    curve = srgb_curve(1024)
    return profile(
        b"mntr",
        b"RGB ",
        b"XYZ ",
        [
            (b"desc", text_description("sRGB IEC61966-2.1")),
            (b"cprt", text_type("No copyright, use freely")),
            (b"wtpt", xyz_type(D65)),
            (b"rXYZ", xyz_type(tuple(row[0] for row in SRGB_D50))),
            (b"gXYZ", xyz_type(tuple(row[1] for row in SRGB_D50))),
            (b"bXYZ", xyz_type(tuple(row[2] for row in SRGB_D50))),
            (b"rTRC", curve),
            (b"gTRC", curve),
            (b"bTRC", curve),
        ],
    )


def srgb_header(data):
    lines = [
        "#ifndef LITRYN_SRGB_PROFILE_H",
        "#define LITRYN_SRGB_PROFILE_H",
        "",
        "/* Generated by tools/icc_profiles.py: do not edit. IEC 61966-2-1 sRGB as an ICC v2.1",
        " * display profile, which PDF/X-4 output names for every sRGB colour and image. */",
        "",
        "/* clang-format off */",
        f"static const unsigned char litryn_srgb_profile[{len(data)}] = {{",
    ]
    for at in range(0, len(data), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[at : at + 16]) + ",")
    lines += ["};", "/* clang-format on */", "", "#endif", ""]
    return "\n".join(lines).encode()


def in_gamut(rgb):
    """Whether the ideal press prints an 8-bit sRGB colour (its own model, not littleCMS)."""

    def linear(v):
        v /= 255
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4

    lab = lab_from_xyz(matrix_apply(SRGB_D50, tuple(linear(v) for v in rgb)))
    return delta_e(press_lab(press_cmyk(lab)), lab) < 1


def verify(cmyk_bytes, srgb_bytes):
    from io import BytesIO

    from PIL import Image, ImageCms

    cmyk = ImageCms.ImageCmsProfile(BytesIO(cmyk_bytes))
    srgb = ImageCms.ImageCmsProfile(BytesIO(srgb_bytes))
    print("littleCMS", ImageCms.core.littlecms_version)
    print(
        "cmyk:", ImageCms.getProfileDescription(cmyk).strip(), ImageCms.getProfileInfo(cmyk).strip()
    )
    print("srgb:", ImageCms.getProfileDescription(srgb).strip())
    steps = range(0, 256, 17)
    colours = [(r, g, b) for r in steps for g in steps for b in steps]
    image = Image.new("RGB", (len(colours), 1))
    image.putdata(colours)
    for intent in (ImageCms.Intent.PERCEPTUAL, ImageCms.Intent.RELATIVE_COLORIMETRIC):
        out = ImageCms.buildTransform(srgb, cmyk, "RGB", "CMYK", intent)
        back = ImageCms.buildTransform(cmyk, srgb, "CMYK", "RGB", intent)
        printed = ImageCms.applyTransform(image, out)
        data = ImageCms.applyTransform(printed, back).tobytes()
        returned = [tuple(data[i : i + 3]) for i in range(0, len(data), 3)]
        for name, inside in (("every", False), ("in-gamut", True)):
            errors = sorted(
                max(abs(p - q) for p, q in zip(a, b))
                for a, b in zip(colours, returned)
                if not inside or in_gamut(a)
            )
            print(
                f"intent {int(intent)}: RGB -> CMYK -> RGB, {name} colour of {len(errors)}, "
                f"worst channel error median {errors[len(errors) // 2]}, 95th "
                f"{errors[len(errors) * 95 // 100]}, max {errors[-1]} (of 255)"
            )
        black = ImageCms.applyTransform(Image.new("RGB", (1, 1), (0, 0, 0)), out).getpixel((0, 0))
        white = ImageCms.applyTransform(Image.new("RGB", (1, 1), (255, 255, 255)), out).getpixel(
            (0, 0)
        )
        print(f"  #000 -> CMYK {black}, #fff -> CMYK {white}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="compare with the committed files")
    parser.add_argument(
        "--verify", action="store_true", help="also check them with Pillow ImageCms"
    )
    args = parser.parse_args()
    cmyk = build_cmyk()
    srgb = build_srgb()
    header = srgb_header(srgb)
    if args.check or args.verify:
        stale = [
            p
            for p, d in ((CMYK_PATH, cmyk), (SRGB_PATH, header))
            if not p.exists() or p.read_bytes() != d
        ]
        for path in stale:
            print(f"{path.relative_to(ROOT)} differs from tools/icc_profiles.py", file=sys.stderr)
        if args.verify:
            verify(cmyk, srgb)
        return 1 if stale else 0
    CMYK_PATH.write_bytes(cmyk)
    SRGB_PATH.write_bytes(header)
    print(f"wrote {CMYK_PATH.relative_to(ROOT)} ({len(cmyk)} bytes), {SRGB_PATH.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
