"""Writes the PNG form fixtures in this directory, original and small, and prints each one's
expected decoded pixels: straight 8-bit RGBA, top-left first, as a SHA-256 digest for
tests/test_raster_png.c. The expectation is computed here by the PNG specification's rules, not
by libpng: samples below 8 bits scaled by 255 / (2^depth - 1), 16-bit samples rounded to
v * 255 / 65535, a palette's entries looked up, tRNS matched on the stored samples (before any
scaling) or read per palette entry, grey copied to red, green and blue, and opaque forms given
alpha 255. Run with python3 -I from the repository root; the fixtures are committed, so this
runs only to change them."""

import hashlib
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent


def chunk(kind, data):
    body = kind + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))


def pack(samples, depth):
    """One row's samples at `depth` bits, most significant first."""
    if depth == 16:
        return b"".join(struct.pack(">H", v) for v in samples)
    if depth == 8:
        return bytes(samples)
    out, acc, bits = bytearray(), 0, 0
    for v in samples:
        acc = (acc << depth) | v
        bits += depth
        if bits == 8:
            out.append(acc)
            acc, bits = 0, 0
    if bits:
        out.append(acc << (8 - bits))
    return bytes(out)


ADAM7 = (
    (0, 0, 8, 8),
    (4, 0, 8, 8),
    (0, 4, 4, 8),
    (2, 0, 4, 4),
    (0, 2, 2, 4),
    (1, 0, 2, 2),
    (0, 1, 1, 2),
)


def write(name, width, height, depth, colour, rows, interlace=False, trns=None, palette=None):
    """rows: per row, a flat list of samples (channels interleaved). Rows alternate filter None
    and Sub, so both reach the decoder. Interlaced, each Adam7 pass is its own reduced image,
    packed from its own first pixel (PNG 8.2), an empty pass having no rows."""
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    bpp = max(1, channels * depth // 8)
    raw = bytearray()
    lines = rows
    if interlace:
        lines = []
        for x0, y0, dx, dy in ADAM7:
            if x0 >= width or y0 >= height:
                continue
            for y in range(y0, height, dy):
                lines.append(
                    [
                        v
                        for x in range(x0, width, dx)
                        for v in rows[y][x * channels : (x + 1) * channels]
                    ]
                )
    for y, samples in enumerate(lines):
        line = pack(samples, depth)
        if y % 2:
            raw.append(1)
            raw += bytes(
                (line[i] - (line[i - bpp] if i >= bpp else 0)) & 255 for i in range(len(line))
            )
        else:
            raw.append(0)
            raw += line
    out = b"\x89PNG\r\n\x1a\n" + chunk(
        b"IHDR", struct.pack(">IIBBBBB", width, height, depth, colour, 0, 0, int(interlace))
    )
    if palette is not None:
        out += chunk(b"PLTE", b"".join(bytes(c) for c in palette))
    if trns is not None:
        out += chunk(b"tRNS", trns)
    out += chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    (HERE / f"{name}.png").write_bytes(out)


def flat(groups):
    """One row's samples from per-pixel groups."""
    return [v for g in groups for v in g]


def eight(v, depth):
    if depth == 16:
        return (v * 255 + 32767) // 65535
    return v * 255 // ((1 << depth) - 1)


def expected(width, height, depth, colour, rows, trns=None, palette=None):
    rgba = bytearray()
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    for samples in rows:
        for x in range(width):
            px = samples[x * channels : (x + 1) * channels]
            if colour == 3:
                r, g, b = palette[px[0]]
                a = trns[px[0]] if trns is not None and px[0] < len(trns) else 255
                rgba += bytes((r, g, b, a))
                continue
            values = [eight(v, depth) for v in px]
            if colour in (0, 4):
                values = [values[0]] * 3 + values[1:]
            if colour in (0, 2):
                key = None
                if trns is not None:
                    key = list(struct.unpack(f">{len(trns) // 2}H", trns))
                values.append(0 if key is not None and list(px) == key else 255)
            rgba += bytes(values)
    return hashlib.sha256(rgba).hexdigest()


def forms():
    w, h = 7, 5
    for depth in (1, 2, 4, 8, 16):
        top = (1 << depth) - 1
        rows = [[(x * 3 + y * 5) % (top + 1) for x in range(w)] for y in range(h)]
        if depth == 16:
            rows[0][0], rows[0][1] = 0x00FF, 0x1234  # scale and strip differ at 0x00FF
        yield f"grey{depth}", w, h, depth, 0, rows, {}
    rows16 = [[0x1234, 0x1235, 0xFFFF, 0x0000, 0x8080, 0x1234, 0x7FFF] for _ in range(h)]
    # 0x1234 and 0x1235 both scale to 0x12: only the first is transparent.
    yield "grey16-trns", w, h, 16, 0, rows16, {"trns": struct.pack(">H", 0x1234)}
    rows8 = [[(x * 40 + y) % 256 for x in range(w)] for y in range(h)]
    yield "grey8-trns", w, h, 8, 0, rows8, {"trns": struct.pack(">H", 40)}
    for depth in (8, 16):
        top = (1 << depth) - 1
        rows = [
            flat([(x * 37 + y) * 1031 % (top + 1), (x * top) // (w - 1)] for x in range(w))
            for y in range(h)
        ]
        yield f"grey-alpha{depth}", w, h, depth, 4, rows, {}
    for depth in (8, 16):
        top = (1 << depth) - 1
        rgb = [
            flat(
                [(x * 997 + y * 31) % (top + 1), (y * 4093) % (top + 1), top - x] for x in range(w)
            )
            for y in range(h)
        ]
        yield f"rgb{depth}", w, h, depth, 2, rgb, {}
        rgba = [
            flat(
                [
                    (x * 997) % (top + 1),
                    (y * 211) % (top + 1),
                    top // 3,
                    (x * y * 977) % (top + 1),
                ]
                for x in range(w)
            )
            for y in range(h)
        ]
        yield f"rgba{depth}", w, h, depth, 6, rgba, {}
    keyed = [
        flat([10, 20, 30] if (x + y) % 3 == 0 else [x * 30, y * 40, 200] for x in range(w))
        for y in range(h)
    ]
    yield "rgb8-trns", w, h, 8, 2, keyed, {"trns": struct.pack(">HHH", 10, 20, 30)}
    keyed16 = [
        flat(
            [0x0A0B, 0x1415, 0x1E1F] if (x + y) % 3 == 0 else [0x0A0C, 0x1415, 0x1E1F]
            for x in range(w)
        )
        for y in range(h)
    ]
    yield "rgb16-trns", w, h, 16, 2, keyed16, {"trns": struct.pack(">HHH", 0x0A0B, 0x1415, 0x1E1F)}
    for depth in (1, 2, 4, 8):
        n = min(1 << depth, 40)
        palette = [((i * 67) % 256, (i * 151) % 256, (255 - i * 13) % 256) for i in range(n)]
        rows = [[(x + y * 3) % n for x in range(w)] for y in range(h)]
        yield f"palette{depth}", w, h, depth, 3, rows, {"palette": palette}
    palette = [((i * 67) % 256, (i * 151) % 256, (i * 29) % 256) for i in range(12)]
    rows = [[(x * 5 + y) % 12 for x in range(w)] for y in range(h)]
    # tRNS for the first five entries only: the rest stay opaque.
    yield (
        "palette8-trns",
        w,
        h,
        8,
        3,
        rows,
        {"palette": palette, "trns": bytes([0, 64, 128, 192, 250])},
    )
    # Interlaced at 2 bits, 7 wide: passes whose rows end inside a byte; the same pixels.
    palette = [((i * 67) % 256, (i * 151) % 256, (255 - i * 13) % 256) for i in range(4)]
    rows = [[(x + y * 3) % 4 for x in range(w)] for y in range(h)]
    yield "palette2-adam7", w, h, 2, 3, rows, {"palette": palette, "interlace": True}


def main():
    names = []
    for name, w, h, depth, colour, rows, extra in forms():
        write(
            name,
            w,
            h,
            depth,
            colour,
            rows,
            interlace=extra.get("interlace", False),
            trns=extra.get("trns"),
            palette=extra.get("palette"),
        )
        digest = expected(
            w, h, depth, colour, rows, trns=extra.get("trns"), palette=extra.get("palette")
        )
        names.append(name)
        print(f'    {{"{name}.png", {w}, {h}, "{digest}"}},')
    print(" ".join(names), file=sys.stderr)


if __name__ == "__main__":
    main()
