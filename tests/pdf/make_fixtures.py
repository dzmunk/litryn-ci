#!/usr/bin/env python3
"""Writes the placed-PDF fixtures (tests/pdf/README.md) and the example's PDFs.

Every byte is computed here: the PDF syntax, the cross-reference sections and a small
deterministic DEFLATE encoder (stored, fixed and dynamic Huffman blocks with greedy LZ77), so
the files are the same on every machine and with every zlib. Run from the repository root:

    python3 tests/pdf/make_fixtures.py

and compare `git status`: the committed files are this script's output.
"""

from __future__ import annotations

import heapq
import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]

# --- DEFLATE (RFC 1950 and 1951), written for determinism, not size. -----------------------

LENGTH_BASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83]
LENGTH_BASE += [99, 115, 131, 163, 195, 227, 258]
LENGTH_EXTRA = [0] * 8 + [1] * 4 + [2] * 4 + [3] * 4 + [4] * 4 + [5] * 4 + [0]
DIST_BASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769]
DIST_BASE += [1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577]
DIST_EXTRA = [0, 0, 0, 0] + [n for n in range(1, 14) for _ in (0, 1)]
CL_ORDER = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15]


class Bits:
    def __init__(self) -> None:
        self.out = bytearray()
        self.acc = 0
        self.count = 0

    def put(self, value: int, width: int) -> None:
        self.acc |= value << self.count
        self.count += width
        while self.count >= 8:
            self.out.append(self.acc & 255)
            self.acc >>= 8
            self.count -= 8

    def code(self, code: int, width: int) -> None:
        # Huffman codes are packed from their most significant bit.
        self.put(int(f"{code:0{width}b}"[::-1], 2) if width else 0, width)

    def align(self) -> None:
        if self.count:
            self.put(0, 8 - self.count)


def lz77(data: bytes) -> list[tuple[int, int]]:
    """Greedy matches over a 32 KiB window: (literal, 0) or (length, distance)."""
    tokens: list[tuple[int, int]] = []
    chains: dict[bytes, list[int]] = {}
    i = 0
    while i < len(data):
        best = (0, 0)
        key = data[i : i + 3]
        if len(key) == 3:
            for start in reversed(chains.get(key, [])[-64:]):
                if i - start > 32768:
                    break
                n = 0
                while n < 258 and i + n < len(data) and data[start + n] == data[i + n]:
                    n += 1
                if n > best[0]:
                    best = (n, i - start)
        step = best[0] if best[0] >= 3 else 1
        tokens.append(best if best[0] >= 3 else (data[i], 0))
        for k in range(i, i + step):
            chains.setdefault(data[k : k + 3], []).append(k)
        i += step
    return tokens


def lengths_of(freq: list[int], limit: int) -> list[int]:
    """Huffman code lengths, frequencies halved until no code is longer than the limit."""
    freq = list(freq)
    while True:
        used = [(f, s) for s, f in enumerate(freq) if f]
        out = [0] * len(freq)
        if len(used) == 1:
            out[used[0][1]] = 1
            return out
        heap = [(f, n, [s]) for n, (f, s) in enumerate(used)]
        heapq.heapify(heap)
        tie = len(heap)
        while len(heap) > 1:
            fa, _, a = heapq.heappop(heap)
            fb, _, b = heapq.heappop(heap)
            for s in a + b:
                out[s] += 1
            heapq.heappush(heap, (fa + fb, tie, a + b))
            tie += 1
        if max(out) <= limit:
            return out
        freq = [(f + 1) // 2 if f else 0 for f in freq]


def canonical(lengths: list[int]) -> list[int]:
    codes = [0] * len(lengths)
    code = 0
    for width in range(1, 16):
        for s, n in enumerate(lengths):
            if n == width:
                codes[s] = code
                code += 1
        code <<= 1
    return codes


def symbol(length: int, base: list[int]) -> int:
    k = 0
    while k + 1 < len(base) and base[k + 1] <= length:
        k += 1
    return k


def put_tokens(b: Bits, tokens, lit_codes, lit_lengths, dist_codes, dist_lengths) -> None:
    for value, dist in tokens:
        if not dist:
            b.code(lit_codes[value], lit_lengths[value])
            continue
        k = symbol(value, LENGTH_BASE)
        b.code(lit_codes[257 + k], lit_lengths[257 + k])
        b.put(value - LENGTH_BASE[k], LENGTH_EXTRA[k])
        d = symbol(dist, DIST_BASE)
        b.code(dist_codes[d], dist_lengths[d])
        b.put(dist - DIST_BASE[d], DIST_EXTRA[d])
    b.code(lit_codes[256], lit_lengths[256])


def deflate(data: bytes, mode: str) -> bytes:
    b = Bits()
    if mode == "stored":
        chunks = [data[i : i + 65535] for i in range(0, len(data), 65535)] or [b""]
        for n, chunk in enumerate(chunks):
            b.put(1 if n == len(chunks) - 1 else 0, 1)
            b.put(0, 2)
            b.align()
            b.put(len(chunk), 16)
            b.put(len(chunk) ^ 0xFFFF, 16)
            b.out += chunk
    else:
        tokens = lz77(data)
        b.put(1, 1)
        if mode == "fixed":
            b.put(1, 2)
            lit = [8] * 144 + [9] * 112 + [7] * 24 + [8] * 8
            dist = [5] * 30
        else:
            b.put(2, 2)
            lf = [0] * 286
            df = [0] * 30
            for value, d in tokens:
                if d:
                    lf[257 + symbol(value, LENGTH_BASE)] += 1
                    df[symbol(d, DIST_BASE)] += 1
                else:
                    lf[value] += 1
            lf[256] = 1
            lit = lengths_of(lf, 15)
            dist = lengths_of(df, 15) if any(df) else [1, 1] + [0] * 28
            hlit = max(257, max(s for s, n in enumerate(lit) if n) + 1)
            hdist = max(1, max(s for s, n in enumerate(dist) if n) + 1)
            # Code lengths run-length coded with 16 (repeat previous), 17 and 18 (zeros).
            seq = lit[:hlit] + dist[:hdist]
            runs: list[tuple[int, int]] = []
            i = 0
            while i < len(seq):
                n = 1
                while i + n < len(seq) and seq[i + n] == seq[i]:
                    n += 1
                if seq[i] == 0 and n >= 3:
                    n = min(n, 138)
                    runs.append((18, n - 11) if n >= 11 else (17, n - 3))
                elif seq[i] and n >= 4:
                    n = min(n, 7)
                    runs.append((seq[i], 0))
                    runs.append((16, n - 4))
                else:
                    n = 1
                    runs.append((seq[i], 0))
                i += n
            cf = [0] * 19
            for s, _ in runs:
                cf[s] += 1
            cl = lengths_of(cf, 7)
            hclen = max(4, max(k for k, s in enumerate(CL_ORDER) if cl[s]) + 1)
            b.put(hlit - 257, 5)
            b.put(hdist - 1, 5)
            b.put(hclen - 4, 4)
            for k in range(hclen):
                b.put(cl[CL_ORDER[k]], 3)
            cc = canonical(cl)
            for s, extra in runs:
                b.code(cc[s], cl[s])
                if s >= 16:
                    b.put(extra, {16: 2, 17: 3, 18: 7}[s])
        put_tokens(b, tokens, canonical(lit), lit, canonical(dist), dist)
    b.align()
    return bytes(b.out)


def adler32(data: bytes) -> int:
    a, s = 1, 0
    for byte in data:
        a = (a + byte) % 65521
        s = (s + a) % 65521
    return (s << 16) | a


def zlib_stream(data: bytes, mode: str) -> bytes:
    return b"\x78\x01" + deflate(data, mode) + struct.pack(">I", adler32(data))


def png_up(rows: list[bytes]) -> bytes:
    """The PNG Up predictor (12) over equal rows, each led by its filter byte."""
    out = bytearray()
    prior = bytes(len(rows[0]))
    for row in rows:
        out.append(2)
        out += bytes((x - p) & 255 for x, p in zip(row, prior))
        prior = row
    return bytes(out)


# --- PDF ------------------------------------------------------------------------------------


def stream(head: str, data: bytes) -> bytes:
    return f"<< {head} /Length {len(data)} >>\nstream\n".encode() + data + b"\nendstream"


def flate(head: str, data: bytes, mode: str) -> bytes:
    return stream(f"{head} /Filter /FlateDecode".strip(), zlib_stream(data, mode))


class Pdf:
    def __init__(self, version: str) -> None:
        self.version = version
        self.objects: dict[int, bytes] = {}

    def __setitem__(self, number: int, body: bytes | str) -> None:
        self.objects[number] = body.encode() if isinstance(body, str) else body

    def head(self) -> bytearray:
        return bytearray(f"%PDF-{self.version}\n%\xe2\xe3\xcf\xd3\n".encode("latin-1"))

    def classic(self, trailer: str, numbers=None, out=None, prev=None) -> bytes:
        """A classic cross-reference table: the whole file, or one update appended to `out`."""
        out = out if out is not None else self.head()
        numbers = sorted(numbers if numbers is not None else self.objects)
        offsets = {}
        for n in numbers:
            offsets[n] = len(out)
            out += f"{n} 0 obj\n".encode() + self.objects[n] + b"\nendobj\n"
        xref = len(out)
        out += b"xref\n"
        if prev is None:
            out += f"0 {max(numbers) + 1}\n0000000000 65535 f \n".encode()
            for n in range(1, max(numbers) + 1):
                used = n in offsets
                out += f"{offsets.get(n, 0):010d} 00000 {'n' if used else 'f'} \n".encode()
        else:
            for n in numbers:
                out += f"{n} 1\n{offsets[n]:010d} 00000 n \n".encode()
        size = max(self.objects) + 1
        extra = f" /Prev {prev}" if prev is not None else ""
        out += f"trailer\n<< /Size {size} {trailer}{extra} >>\n".encode()
        out += f"startxref\n{xref}\n%%EOF\n".encode()
        return bytes(out)

    def compressed(self, trailer: str, packed: list[int], mode: str) -> bytes:
        """Objects `packed` in one object stream, the rest direct, indexed by an xref stream
        with the PNG Up predictor."""
        out = self.head()
        size = max(self.objects) + 3
        objstm, xref_number = size - 2, size - 1
        offsets: dict[int, tuple[int, int, int]] = {0: (0, 0, 65535)}
        for n in sorted(set(self.objects) - set(packed)):
            offsets[n] = (1, len(out), 0)
            out += f"{n} 0 obj\n".encode() + self.objects[n] + b"\nendobj\n"
        header, body = [], bytearray()
        for k, n in enumerate(packed):
            header.append(f"{n} {len(body)}")
            body += self.objects[n] + b"\n"
            offsets[n] = (2, objstm, k)
        first = " ".join(header).encode() + b"\n"
        offsets[objstm] = (1, len(out), 0)
        out += f"{objstm} 0 obj\n".encode()
        out += flate(f"/Type /ObjStm /N {len(packed)} /First {len(first)}", first + body, mode)
        out += b"\nendobj\n"
        offsets[xref_number] = (1, len(out), 0)
        rows = []
        for n in range(size):
            kind, a, b = offsets.get(n, (0, 0, 0))
            assert a < 65536
            rows.append(struct.pack(">BHH", kind, a, b))
        data = zlib_stream(png_up(rows), mode)
        out += f"{xref_number} 0 obj\n".encode()
        out += stream(
            f"/Type /XRef /Size {size} /W [1 2 2] {trailer} /Filter /FlateDecode "
            "/DecodeParms << /Predictor 12 /Columns 5 >>",
            data,
        )
        out += f"\nendobj\nstartxref\n{offsets[xref_number][1]}\n%%EOF\n".encode()
        return bytes(out)


# A Type 3 font of five block letters (L, I, T, R, Y, N), its glyphs drawn in a 1000 unit em:
# embedded by definition, so a placed page's text needs no font file of anyone else's.
GLYPHS = {
    "L": (600, ["100 0 120 700 re", "100 0 450 120 re"]),
    "I": (320, ["100 0 120 700 re"]),
    "T": (600, ["240 0 120 580 re", "40 580 520 120 re"]),
    "R": (
        620,
        [
            "100 0 120 700 re",
            "100 580 380 120 re",
            "380 340 120 360 re",
            "100 300 380 110 re",
            "360 0 130 300 re",
        ],
    ),
    "Y": (
        620,
        ["250 0 120 380 re", "60 380 120 320 re", "440 380 120 320 re", "60 300 500 110 re"],
    ),
    "N": (660, ["90 0 120 700 re", "450 0 120 700 re", "90 580 480 120 re"]),
}


def type3_font(pdf: Pdf, first_number: int) -> str:
    """Writes the glyph procedures from `first_number`; returns the font dictionary."""
    procs = []
    for k, (name, (width, parts)) in enumerate(sorted(GLYPHS.items())):
        body = f"{width} 0 0 0 {width} 700 d1\n" + "\n".join(parts) + "\nf\n"
        pdf[first_number + k] = stream("", body.encode())
        procs.append(f"/{name} {first_number + k} 0 R")
    codes = sorted(ord(c) for c in GLYPHS)
    widths = " ".join(
        str(GLYPHS[chr(c)][0]) if chr(c) in GLYPHS else "0" for c in range(codes[0], codes[-1] + 1)
    )
    differences = " ".join(f"{c} /{chr(c)}" for c in codes)
    return (
        "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 700 700] "
        "/FontMatrix [0.001 0 0 0.001 0 0] "
        f"/CharProcs << {' '.join(procs)} >> "
        f"/Encoding << /Type /Encoding /Differences [{differences}] >> "
        f"/FirstChar {codes[0]} /LastChar {codes[-1]} /Widths [{widths}] /Resources << >> >>"
    )


def picture(width: int, height: int) -> bytes:
    """An original 8-bit RGB ramp: (x * 255 / (w - 1), y * 255 / (h - 1), 160)."""
    return bytes(
        v
        for y in range(height)
        for x in range(width)
        for v in (x * 255 // (width - 1), y * 255 // (height - 1), 160)
    )


def sheet(width: float, height: float, label: str) -> bytes:
    """A proof sheet: a light ground, a red triangle in the top-left corner and a blue bar along
    the bottom (so any rotation or mirroring shows), the word LITRYN and the picture."""
    return (
        f"q 0.96 0.94 0.88 rg 0 0 {width} {height} re f Q\n"
        f"q 0.80 0.10 0.10 rg 0 {height} m {height / 3:g} {height} l 0 {height * 2 / 3:g} l f Q\n"
        f"q 0.10 0.25 0.75 rg 0 0 {width} {height / 10:g} re f Q\n"
        f"q 0.15 0.15 0.15 rg BT /F1 {height / 5:g} Tf {width / 4:g} {height / 2:g} Td "
        f"(LITRYN) Tj ET Q\n"
        f"q {width / 5:g} 0 0 {height / 4:g} {width * 0.7:g} {height * 0.55:g} cm /Im1 Do Q\n"
        f"% {label}\n"
    ).encode()


def proof(
    version: str,
    box: str,
    content_mode: str,
    width: float,
    height: float,
    label: str,
    extra: str = "",
) -> Pdf:
    """One page: catalog 1, pages 2, page 3, content 4, picture 5, glyphs from 10."""
    pdf = Pdf(version)
    pdf[1] = "<< /Type /Catalog /Pages 2 0 R >>"
    pdf[2] = f"<< /Type /Pages /Kids [3 0 R] /Count 1 {extra} >>"
    pdf[3] = (
        f"<< /Type /Page /Parent 2 0 R {box} /Contents 4 0 R "
        "/Resources << /Font << /F1 6 0 R >> /XObject << /Im1 5 0 R >> >> >>"
    )
    pdf[4] = flate("", sheet(width, height, label), content_mode)
    pdf[5] = flate(
        "/Type /XObject /Subtype /Image /Width 8 /Height 6 /ColorSpace /DeviceRGB "
        "/BitsPerComponent 8",
        picture(8, 6),
        "fixed",
    )
    pdf[6] = type3_font(pdf, 10)
    return pdf


def fixtures() -> dict[str, bytes]:
    out = {}
    # A classic table, one page 200 by 100 points, its contents in a dynamic Huffman block.
    out["tests/pdf/classic.pdf"] = proof(
        "1.4", "/MediaBox [0 0 200 100]", "dynamic", 200, 100, "classic"
    ).classic("/Root 1 0 R")
    # The same page turned a quarter clockwise by an inherited /Rotate: 100 by 200 shown.
    out["tests/pdf/rotated.pdf"] = proof(
        "1.4", "/MediaBox [0 0 200 100]", "fixed", 200, 100, "rotated", "/Rotate 90"
    ).classic("/Root 1 0 R")
    # A crop box inside a 300 by 200 media box inherited from the page tree, and the other
    # boxes each inside it; the sheet is drawn over the whole media box.
    cropped = proof(
        "1.4",
        "/CropBox [250 160 40 30] /BleedBox [30 20 260 170] /TrimBox [60 40 240 150] "
        "/ArtBox [70 50 230 140]",
        "stored",
        300,
        200,
        "cropped",
        "/MediaBox [0 0 300 200]",
    )
    out["tests/pdf/cropped.pdf"] = cropped.classic("/Root 1 0 R")
    # Two pages, the catalog, page tree, pages and font in an object stream, an xref stream
    # with the PNG Up predictor; page 2 is 150 by 250 with an indirect /Length.
    two = proof("1.5", "/MediaBox [0 0 200 100]", "dynamic", 200, 100, "page 1")
    two[2] = "<< /Type /Pages /Kids [3 0 R 7 0 R] /Count 2 >>"
    two[7] = (
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 150 250] /Contents 8 0 R "
        "/Resources << /Font << /F1 6 0 R >> /XObject << /Im1 5 0 R >> >> >>"
    )
    page2 = zlib_stream(sheet(150, 250, "page 2"), "fixed")
    two[8] = b"<< /Length 9 0 R /Filter /FlateDecode >>\nstream\n" + page2 + b"\nendstream"
    two[9] = str(len(page2))
    out["tests/pdf/object-streams.pdf"] = two.compressed(
        "/Root 1 0 R", [1, 2, 3, 6, 7, 9], "dynamic"
    )
    # Contents as an array of two streams that share graphics state: the first opens q and
    # sets the colour, the second (unfiltered) draws and closes Q.
    split = proof("1.4", "/MediaBox [0 0 200 100]", "fixed", 200, 100, "split")
    split[3] = (
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Contents [4 0 R 7 0 R] "
        "/Resources << /Font << /F1 6 0 R >> /XObject << /Im1 5 0 R >> >> >>"
    )
    split[4] = flate("", sheet(200, 100, "split") + b"q 0.2 0.6 0.3 rg\n", "fixed")
    split[7] = stream("", b"150 70 30 20 re f Q\n")
    out["tests/pdf/contents-array.pdf"] = split.classic("/Root 1 0 R")
    # An incremental update: the original page, then a second section (with /Prev) replacing
    # its contents with a sheet labelled "updated".
    base = proof("1.4", "/MediaBox [0 0 200 100]", "stored", 200, 100, "original")
    first = base.classic("/Root 1 0 R")
    base[4] = flate("", sheet(200, 100, "updated"), "dynamic")
    out["tests/pdf/incremental.pdf"] = base.classic(
        "/Root 1 0 R", numbers=[4], out=bytearray(first), prev=first.rindex(b"\nxref\n") + 1
    )
    # The example's pages: a two-page leaflet in object streams, and its cover turned a
    # quarter (Rotate 270) with a crop box.
    leaflet = proof("1.5", "/MediaBox [0 0 288 180]", "dynamic", 288, 180, "leaflet front")
    leaflet[2] = "<< /Type /Pages /Kids [3 0 R 7 0 R] /Count 2 >>"
    leaflet[7] = (
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 288 180] /Contents 8 0 R "
        "/Resources << /Font << /F1 6 0 R >> /XObject << /Im1 5 0 R >> >> >>"
    )
    back = sheet(288, 180, "leaflet back") + b"q 0.10 0.45 0.30 rg 200 120 60 40 re f Q\n"
    leaflet[8] = flate("", back, "dynamic")
    out["examples/resources/leaflet.pdf"] = leaflet.compressed(
        "/Root 1 0 R", [1, 2, 3, 6, 7], "dynamic"
    )
    cover = proof(
        "1.4",
        "/MediaBox [0 0 288 180] /CropBox [12 12 276 168] /Rotate 270",
        "dynamic",
        288,
        180,
        "leaflet cover",
    )
    out["examples/resources/leaflet-cover.pdf"] = cover.classic("/Root 1 0 R")
    return out


def main() -> int:
    for name, data in fixtures().items():
        (ROOT / name).write_bytes(data)
    return 0


if __name__ == "__main__":
    sys.exit(main())
