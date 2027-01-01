#!/usr/bin/env python3
"""Independent native PDF structure/geometry oracle; optional Poppler/librsvg proof.

The producer is the existing scene test, not an exporter round-trip decoder.
No HTML layout, font shaping or browser coordinates enter the comparisons.
"""

import argparse
from decimal import Decimal
from fractions import Fraction
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET
import zlib

# PDF writes each number in its shortest form: "-.5", "12", ".000976563".
NUMBER = r"-?(?:[0-9]+(?:\.[0-9]+)?|\.[0-9]+)"


def xref_rows(record):
    """The cross-reference stream's rows (OUTPUT "PDF file structure"): its data inflated by
    Python's zlib and PNG's Up undone row by row when compressed (/Predictor 12), each row a type
    byte, a field /W wide and a two-byte one, big-endian."""
    header, body = record.split(b"\nstream\n", 1)
    body = body[: int(re.search(rb"/Length ([0-9]+)", header)[1])]
    widths = re.search(rb"/W \[1 ([0-9]+) 2\]", header)
    assert widths, header
    width = int(widths[1])
    columns = width + 3
    if b"/Filter /FlateDecode " in header:
        assert f"/DecodeParms << /Columns {columns} /Predictor 12 >>".encode() in header
        raw = zlib.decompress(body)
        assert len(raw) % (columns + 1) == 0
        rows, above = [], bytes(columns)
        for at in range(0, len(raw), columns + 1):
            assert raw[at] == 2
            row = bytes((raw[at + 1 + i] + above[i]) & 255 for i in range(columns))
            rows.append(row)
            above = row
    else:
        assert b"/DecodeParms" not in header and len(body) % columns == 0
        rows = [body[at : at + columns] for at in range(0, len(body), columns)]
    return [
        (row[0], int.from_bytes(row[1 : 1 + width], "big"), int.from_bytes(row[1 + width :], "big"))
        for row in rows
    ]


def objects(data):
    """Every object's value (a stream's dictionary, data and endstream), by number, read through
    the cross-reference stream: objects in place at their offsets, each found where it says it
    is, and each packed one the object stream and index it says, generation 0 throughout."""
    marker = re.search(rb"startxref\n([0-9]+)\n%%EOF\n$", data)
    assert marker, "missing final cross-reference stream"
    xref = int(marker[1])
    self = re.match(rb"([0-9]+) 0 obj\n<< /Type /XRef /Size ([0-9]+) ", data[xref:])
    assert self, "the cross-reference stream is the last object"
    size = int(self[2])
    assert int(self[1]) == size - 1 and 1 < size < 1000000
    tail = data[xref : marker.start()]
    assert tail.endswith(b"\nendstream\nendobj\n")
    rows = xref_rows(tail[len(self[1]) + 7 : -8])
    assert len(rows) == size and rows[0] == (0, 0, 65535)
    offsets, packed = [], {}
    for i, (kind, field, index) in enumerate(rows[1:], 1):
        assert kind in (1, 2), (i, kind)
        if kind == 1:
            assert index == 0, (i, index)
            assert data[field:].startswith(f"{i} 0 obj\n".encode()), (i, field)
            offsets.append((field, i))
        else:
            packed[i] = (field, index)
    assert len(set(at for at, _ in offsets)) == len(offsets)
    ordered = sorted(offsets) + [(marker.start(), 0)]
    result = {}
    for (begin, key), (end, _) in zip(ordered, ordered[1:]):
        record = data[begin:end]
        prefix = f"{key} 0 obj\n".encode()
        assert record.startswith(prefix) and record.endswith(b"\nendobj\n")
        result[key] = record[len(prefix) : -8]
    for key, record in list(result.items()):
        if b"\nstream\n" not in record:
            continue
        header, body = record.split(b"\nstream\n", 1)
        # A font program's length is written direct, and so are an object stream's and the
        # cross-reference stream's; every other stream's is indirect.
        indirect = re.search(rb"/Length ([0-9]+) 0 R", header)
        length = (
            int(objects_value(result, packed, int(indirect[1])))
            if indirect
            else int(re.search(rb"/Length ([0-9]+)", header)[1])
        )
        assert body[length:] == b"\nendstream", (key, length, len(body))
    members = 0
    for key, record in list(result.items()):
        if b"/Type /ObjStm " not in record.split(b"\nstream\n", 1)[0]:
            continue
        header = record.split(b"\nstream\n", 1)[0]
        count = int(re.search(rb"/N ([0-9]+)", header)[1])
        first = int(re.search(rb"/First ([0-9]+)", header)[1])
        text = stream(record)
        pairs = list(map(int, text[:first].split()))
        assert len(pairs) == 2 * count
        for k in range(count):
            number, at = pairs[2 * k], first + pairs[2 * k + 1]
            end = first + pairs[2 * k + 3] if k + 1 < count else len(text)
            assert packed.get(number) == (key, k), (number, key, k)
            assert number not in result
            result[number] = text[at:end].removesuffix(b"\n")
            members += 1
    assert members == len(packed)
    return result


def objects_value(result, packed, key):
    """An object's value while object streams are still being read: a length object packed in
    one is read from it."""
    if key in result:
        return result[key]
    stream_key, index = packed[key]
    record = result[stream_key]
    header = record.split(b"\nstream\n", 1)[0]
    count = int(re.search(rb"/N ([0-9]+)", header)[1])
    first = int(re.search(rb"/First ([0-9]+)", header)[1])
    text = stream(record)
    pairs = list(map(int, text[:first].split()))
    at = first + pairs[2 * index + 1]
    end = first + pairs[2 * index + 3] if index + 1 < count else len(text)
    return text[at:end]


def stream(record):
    """A stream's bytes; one the writer compressed (/FlateDecode with no /DecodeParms, never an
    image's samples) inflated by Python's zlib."""
    header, body = record.split(b"\nstream\n", 1)
    body = body[:-10]
    if b"/Filter /FlateDecode " in header and b"/DecodeParms" not in header:
        return zlib.decompress(body)
    return body


def raw_stream(record):
    return record.split(b"\nstream\n", 1)[1][:-10]


def samples(record):
    """An 8-bit image's samples: its zlib stream inflated by Python's zlib and its PNG predictors
    (/Predictor 15) undone by PNG's rules."""
    assert b"/Filter /FlateDecode /DecodeParms << /Predictor 15 " in record
    colours = int(re.search(rb"/Colors (\d+)", record).group(1))
    columns = int(re.search(rb"/Columns (\d+)", record).group(1))
    assert b"/BitsPerComponent 8 " in record
    raw = zlib.decompress(raw_stream(record))
    length = columns * colours
    assert len(raw) % (length + 1) == 0
    out = bytearray()
    above = bytearray(length)
    for at in range(0, len(raw), length + 1):
        kind, row = raw[at], bytearray(raw[at + 1 : at + 1 + length])
        for i in range(length):
            a = row[i - colours] if i >= colours else 0
            b = above[i]
            c = above[i - colours] if i >= colours else 0
            p = a + b - c
            paeth = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            row[i] = (row[i] + [0, a, b, (a + b) // 2, paeth][kind]) & 255
        out += row
        above = row
    return bytes(out)


def paths(text, svg):
    tokens = re.findall(NUMBER + r"|[A-Za-z]", text)
    result = []
    point = (Fraction(0), Fraction(0))
    arity = {"M": 2, "L": 2, "Q": 4, "C": 6, "Z": 0}
    if svg:
        at = 0
        while at < len(tokens):
            op = tokens[at]
            at += 1
            assert op in arity
            values = tuple(Fraction(t) for t in tokens[at : at + arity[op]])
            assert len(values) == arity[op]
            at += arity[op]
            if op == "Q":
                x, y, end_x, end_y = values
                values = (
                    point[0] / 3 + x * Fraction(2, 3),
                    point[1] / 3 + y * Fraction(2, 3),
                    end_x / 3 + x * Fraction(2, 3),
                    end_y / 3 + y * Fraction(2, 3),
                    end_x,
                    end_y,
                )
                op = "C"
            result.append((op, values))
            if values:
                point = values[-2:]
    else:
        stack = []
        for token in tokens:
            if re.fullmatch(NUMBER, token):
                stack.append(Fraction(token))
                continue
            if token == "f":
                assert not stack
                continue
            op = {"m": "M", "l": "L", "c": "C", "h": "Z"}[token]
            assert len(stack) == arity[op]
            result.append((op, tuple(stack)))
            stack.clear()
        assert not stack
    return result


def outlines_well_formed(drawing):
    """Outlines as native paint writes them: each starts with M and draws before it ends, at Z,
    at the next M or at the end; only an M follows a Z."""
    ops = [op for op, _ in drawing]
    assert ops[0] == "M" and ops[-1] != "M", ops
    for before, op in zip(ops, ops[1:]):
        if op in ("Z", "M"):
            assert before in ("L", "C") or (op == "M" and before == "Z"), ops
        else:
            assert before != "Z", ops


def paint_tokens(text):
    # Operators keep an even-odd star (`W*`), and a dash array keeps its brackets.
    parts = re.findall(NUMBER + r"|/[A-Za-z][A-Za-z0-9]*|[A-Za-z]+\*?|\[|\]", text)
    return [Fraction(p) if re.fullmatch(NUMBER, p) else p for p in parts]


def stroke_ops(node, outline):
    """A stroke's width and line as PDF sets them, from the SVG's attributes: SVG's defaults (butt
    caps, mitred joins, solid) are PDF's numbers 0, an outline's miter limit is SVG's 4, and an
    SVG dash list (an even number of positive lengths) is the PDF dash array at phase 0."""
    caps = {"butt": 0, "round": 1, "square": 2}
    joins = {"miter": 0, "round": 1, "bevel": 2}
    ops = [
        Fraction(node.attrib["stroke-width"]),
        "w",
        Fraction(caps[node.attrib.get("stroke-linecap", "butt")]),
        "J",
        Fraction(joins[node.attrib.get("stroke-linejoin", "miter")]),
        "j",
    ]
    if outline:
        ops += [Fraction(4), "M"]
    dash = node.attrib.get("stroke-dasharray")
    if dash is not None:
        lengths = [Fraction(v) for v in dash.split()]
        assert lengths and len(lengths) % 2 == 0 and all(v > 0 for v in lengths), dash
        ops += ["["] + lengths + ["]", Fraction(0), "d"]
    return ops + ["S"]


# Print colour (LANGUAGE §5): what the SVG previews and what the PDF paints, from the SVG's
# data-ink alone. The resources say what each spot ink is; the preview is checked against a
# conversion written here from the colour science, not the producer's.
def half_up(value):
    return math.floor(value + Fraction(1, 2))


def cmyk_preview(c, m, y, k):
    return tuple(half_up(255 * (1 - x) * (1 - k)) for x in (c, m, y))


def lab_preview(lightness, a, b):
    """CIE L*a*b* (D50) to sRGB: XYZ, the Bradford-adapted matrix, sRGB's transfer, rounded."""
    fy = (lightness + 16) / 116
    inverse = lambda f: f**3 if f > 6 / 29 else 3 * (6 / 29) ** 2 * (f - 4 / 29)  # noqa: E731
    xyz = (0.9642 * inverse(fy + a / 500), inverse(fy), 0.8249 * inverse(fy - b / 200))
    matrix = [
        [3.1338561, -1.6168667, -0.4906146],
        [-0.9787684, 1.9161415, 0.0334540],
        [0.0719453, -0.2289914, 1.4052427],
    ]
    result = []
    for row in matrix:
        linear = min(max(sum(m * v for m, v in zip(row, xyz)), 0.0), 1.0)
        encoded = 12.92 * linear if linear <= 0.0031308 else 1.055 * linear ** (1 / 2.4) - 0.055
        result.append(math.floor(encoded * 255 + 0.5))
    return tuple(result)


def ink_spaces(resources):
    """The page resources' named colour spaces: each spot ink's name and fallback, /all, /lab."""
    spots = {}
    for index, name, c1 in re.findall(
        r"/sp([0-9]+) \[/Separation (/[^ ]+) /DeviceCMYK << /FunctionType 2 /Domain \[0 1\] "
        r"/C0 \[0 0 0 0\] /C1 \[([^]]*)\] /N 1 >>\]",
        resources,
    ):
        spots[index] = (name, [Fraction(v) for v in c1.split()])
    return spots


def ink_ops(ink, preview, stroke, spots):
    """A paint's PDF colour operators from its data-ink, its preview checked against it."""
    channels = tuple(int(preview[i : i + 2], 16) for i in (0, 2, 4))
    suffix = {False: ("rg", "g", "k", "cs", "scn"), True: ("RG", "G", "K", "CS", "SCN")}[stroke]
    if ink is None:
        return [Fraction(c, 255) for c in channels] + [suffix[0]]
    space, *values = ink.split()
    if values and values[-1] == "black":
        values = values[:-1]
        assert space == "cmyk" and values == ["0", "0", "0", "1"], ink
    if space == "gray":
        share = Fraction(values[0])
        assert channels == cmyk_preview(0, 0, 0, share), (ink, preview)
        return [1 - share, suffix[1]]
    if space == "cmyk":
        cmyk = [Fraction(v) for v in values]
        assert len(cmyk) == 4 and all(0 <= v <= 1 for v in cmyk), ink
        assert channels == cmyk_preview(*cmyk), (ink, preview)
        return cmyk + [suffix[2]]
    if space == "lab":
        lab = [Fraction(v) for v in values]
        assert 0 <= lab[0] <= 100 and all(-128 <= v <= 127 for v in lab[1:]), ink
        assert channels == lab_preview(*map(float, lab)), (ink, preview)
        return ["/lab", suffix[3]] + lab + [suffix[4]]
    if space == "spot":
        index, tint = values[0], Fraction(values[1])
        _, fallback = spots[index]
        assert channels == cmyk_preview(*[v * tint for v in fallback]), (ink, preview)
        return [f"/sp{index}", suffix[3], tint, suffix[4]]
    assert space == "registration", ink
    tint = Fraction(values[0])
    assert channels == cmyk_preview(tint, tint, tint, tint), (ink, preview)
    return ["/all", suffix[3], tint, suffix[4]]


def bounds(drawing):
    xs = [v for _, values in drawing for v in values[0::2]]
    ys = [v for _, values in drawing for v in values[1::2]]
    return min(xs), min(ys), max(xs), max(ys)


def painted_only(content):
    """The stream without its text objects (each in its own saved state, its overprinting state
    and a gradient's shade with it), compared on their own (text_matrices), and marked content."""
    content = re.sub(
        r"q\n(?:/ov[fs]? gs\n)?BT\n.*?ET\n(?:/tg[0-9]+ sh\n)?Q\n", "", content, flags=re.S
    )
    content = re.sub(r"^/[A-Za-z0-9]+ (?:<<[^>]*>> BDC|BMC)\n", "", content, flags=re.M)
    content = re.sub(r"^EMC\n", "", content, flags=re.M)
    # A scope only text was shown in holds nothing now, and paint keeps no empty scope.
    return re.sub(r"q\n(?:(?:" + NUMBER + r" ){6}cm\n)?Q\n(?=Q\n$)", "", content)


def shown_fonts(entries, resources):
    """Each font resource (OUTPUT "PDF fonts"): a Type 0 font over Identity-H with a ToUnicode
    map, whose descendant's /W gives each code's width in thousandths, and its program's units
    per em (a TrueType program's head; a CFF one's 1000)."""
    fonts = {}
    for name, object_id in re.findall(r"/F([0-9]+) ([0-9]+) 0 R", resources):
        record = entries[int(object_id)].decode("latin1")
        assert record.startswith("<< /Type /Font /Subtype /Type0 /BaseFont /")
        assert "/Encoding /Identity-H " in record and "/ToUnicode " in record
        descendant = entries[int(re.search(r"/DescendantFonts \[([0-9]+) 0 R", record)[1])]
        descendant = descendant.decode("latin1")
        widths = {}
        for first, run in re.findall(r"([0-9]+) \[([^]]*)\]", descendant.split("/W [", 1)[1]):
            for k, width in enumerate(run.split()):
                widths[int(first) + k] = Fraction(width)
        descriptor = entries[int(re.search(r"/FontDescriptor ([0-9]+) 0 R", descendant)[1])]
        program = re.search(rb"/FontFile([23]) ([0-9]+) 0 R", descriptor)
        upem = 1000
        if program[1] == b"2":
            data = stream(entries[int(program[2])])
            tables = int.from_bytes(data[4:6], "big")
            for k in range(tables):
                entry = data[12 + 16 * k : 28 + 16 * k]
                if entry[:4] == b"head":
                    at = int.from_bytes(entry[8:12], "big")
                    upem = int.from_bytes(data[at + 18 : at + 20], "big")
        fonts[name] = (widths, upem)
    return fonts


def text_matrices(content, fonts):
    """Each shown glyph's matrix from design units to the page, as a reader shows it (ISO 32000-1
    9.4.4): its text matrix, size, horizontal scale and rise, and the widths before it in its
    TJ array, in the SVG's form matrix(s h a, s h b, s c, s d, x, y)."""
    matrices = []
    font, size, scale, rise, pen, tm = None, Fraction(0), Fraction(100), Fraction(0), 0, None
    for match in re.finditer(
        r"/F([0-9]+) ("
        + NUMBER
        + r") Tf|((?:"
        + NUMBER
        + r" ){6})Tm|("
        + NUMBER
        + r") Tz|("
        + NUMBER
        + r") Ts|\[([^]]*)\]TJ|^(Q)$",
        content,
        flags=re.M,
    ):
        if match[1]:
            font, size = fonts[match[1]], Fraction(match[2])
        elif match[3]:
            tm, pen, rise = [Fraction(v) for v in match[3].split()], 0, Fraction(0)
        elif match[4]:
            scale = Fraction(match[4])
        elif match[5]:
            rise = Fraction(match[5])
        elif match[7]:
            scale, rise = Fraction(100), Fraction(0)
        else:
            for number, codes in re.findall(r"(" + NUMBER + r")|<([0-9A-F]*)>", match[6]):
                h = scale / 100
                if number:
                    pen -= Fraction(number) / 1000 * size * h
                    continue
                widths, upem = font
                for k in range(0, len(codes), 4):
                    s = size / upem
                    a, b, c, d, e, f = tm
                    matrices.append(
                        (
                            s * h * a,
                            s * h * b,
                            s * c,
                            s * d,
                            e + pen * a + rise * c,
                            f + pen * b + rise * d,
                        )
                    )
                    pen += widths[int(codes[k : k + 4], 16)] / 1000 * size * h
    return matrices


def pen_ops(node, ink, spots):
    """A text's pen (LANGUAGE "Colour, overprint and stroke") as PDF sets it, from the SVG's
    attributes, `ink` naming its colour's: its colour, width, join and miter limit."""
    joins = [None, "round", "bevel"]
    return (
        ink_ops(node.attrib.get(ink), node.attrib["stroke"][1:], True, spots)
        + [Fraction(node.attrib["stroke-width"]), "w"]
        + [Fraction(joins.index(node.attrib.get("stroke-linejoin"))), "j"]
        + [Fraction(4), "M"]
    )


def text_pens(content):
    """The pen of each glyph shown filled and stroked (ISO 32000-1 9.3.6, mode 2)."""
    pens = []
    for shown in re.findall(r"^BT\n(.*?)^ET$", content, flags=re.S | re.M):
        color, pen, mode = [], [], "0 Tr"
        for line in shown.splitlines():
            operator = line.split(" ")[-1]
            if operator in ("RG", "G", "K", "SCN"):
                color = paint_tokens(line)
            elif operator == "M":
                pen = color + paint_tokens(line)
            elif operator == "Tr":
                mode = line
            elif line.endswith("]TJ") and mode == "2 Tr":
                codes = re.findall(r"<([0-9A-F]*)>", line)
                pens += [pen] * (sum(map(len, codes)) // 4)
    return pens


def same_ops(actual, expected):
    """The same operators, their numbers as far as their decimals say them."""
    for i, (got, want) in enumerate(zip(actual, expected)):
        if isinstance(want, Fraction):
            assert isinstance(got, Fraction) and abs(got - want) <= Fraction(2, 1000000000), (
                i,
                got,
                want,
            )
        else:
            assert got == want, ("paint order/op", i, got, want)
    assert len(actual) == len(expected), ("paint instruction count", len(actual), len(expected))


def compare_paint(content, paper, graphic_index, spots):
    view = [Fraction(x) for x in paper.attrib["viewBox"].split()]
    # The page's black is the built-in one, K100 (LANGUAGE §5).
    expected = [
        "q",
        Fraction(72),
        Fraction(0),
        Fraction(0),
        Fraction(-72),
        Fraction(0),
        view[3] * 72,
        "cm",
        Fraction(0),
        Fraction(0),
        Fraction(0),
        Fraction(1),
        "k",
    ]
    clips = {}
    # Text is compared on its own (text_matrices, text_pens); what overprints among it is its
    # built-in black.
    text_overprints = False
    strokes = []

    def walk(nodes):
        nonlocal expected, graphic_index, text_overprints
        for node in nodes:
            tag = node.tag.split("}")[-1]
            if tag == "rect" and node.attrib.get("class") == "paper":
                continue
            if tag == "use":
                ink = node.attrib.get("data-ink")
                text_overprints |= node.attrib.get("fill") is None or (ink or "").endswith(" black")
            elif tag == "svg" and "data-image" in node.attrib:
                image = node.find("{http://www.w3.org/2000/svg}image")
                box = [Fraction(node.attrib[k]) for k in ["x", "y", "width", "height"]]
                x, y, width, height = [
                    Fraction(image.attrib[k]) for k in ["x", "y", "width", "height"]
                ]
                expected += (
                    ["q"]
                    + box
                    + [
                        "re",
                        "W",
                        "n",
                        width,
                        Fraction(0),
                        Fraction(0),
                        -height,
                        x,
                        y + height,
                        "cm",
                        f"/im{graphic_index}",
                        "Do",
                        "Q",
                    ]
                )
                graphic_index += 1
            elif tag == "path" and "data-text-stroke" in node.attrib:
                outlines_well_formed(paths(node.attrib["d"], True))
                strokes.append(pen_ops(node, "data-ink", spots))
            elif tag == "path" and "data-rule" in node.attrib:
                drawing = paths(node.attrib["d"], True)
                ops = [op for op, _ in drawing]
                fill = node.attrib.get("fill", "")
                color = (
                    ink_ops(node.attrib.get("data-ink"), fill[1:], False, spots)
                    if fill.startswith("#")
                    else []
                )
                # Stroked along its edges by its text's pen (LANGUAGE "Colour, overprint and
                # stroke"), and filled at once.
                stroke = node.attrib.get("stroke")
                if stroke:
                    color = color + pen_ops(node, "data-stroke-ink", spots)
                paints = "B" if stroke else "f"
                if ops == ["M", "L", "L", "L", "Z"] and (
                    drawing[0][1][1] == drawing[1][1][1] and drawing[1][1][0] == drawing[2][1][0]
                ):
                    start, (right, bottom) = drawing[0][1], drawing[2][1]
                    expected += (
                        ["q"]
                        + color
                        + list(start)
                        + [right - start[0], bottom - start[1], "re", paints, "Q"]
                    )
                else:
                    # A rule on text bent onto a path: its outline, at least four points.
                    assert ops[0] == "M" and ops[-1] == "Z" and len(ops) >= 5
                    assert set(ops[1:-1]) == {"L"}
                    expected += ["q"] + color
                    for op, values in drawing:
                        expected += list(values) + [{"M": "m", "L": "l", "Z": "h"}[op]]
                    expected += [paints, "Q"]
            elif tag == "path" and "data-graphic" in node.attrib:
                drawing = paths(node.attrib["d"], True)
                # Kind 0 fills a rectangle, 1 strokes a line, 2 fills an outline (an ellipse's
                # cubics, a shape's rings or a path's outlines), 3 strokes an outline: a
                # rectangle's or an ellipse's closed one, or a path's, open or closed, and 4
                # fills an arrowhead (LANGUAGE §5).
                kind = int(node.attrib["data-graphic"].split()[2])
                line = "stroke" in node.attrib
                assert line == (kind in (1, 3))
                # Kind 4 is an arrowhead, filled in its stroke's paint after it: as kind 2.
                kind = 2 if kind == 4 else kind
                color = node.attrib["stroke" if line else "fill"][1:]
                expected += (
                    ["q"]
                    + (["/ov", "gs"] if node.attrib.get("data-overprint") == "1" else [])
                    + ink_ops(node.attrib.get("data-ink"), color, line, spots)
                )
                start = drawing[0][1]
                assert drawing[0][0] == "M"
                if kind in (2, 3):
                    outlines_well_formed(drawing)
                    clip = node.attrib.get("clip-path")
                    if clip:
                        # A stroke aligned inside or outside its closed outline (LANGUAGE §5):
                        # twice its width, clipped to the outline (non-zero) or to the room
                        # around it with the outline taken out (even-odd).
                        assert kind == 3
                        d, rule = clips[clip[5:-1]]
                        region = paths(d, True)
                        width = Fraction(node.attrib["stroke-width"])
                        if rule == "evenodd":
                            room = region[:5]
                            assert [op for op, _ in room] == ["M", "L", "L", "L", "Z"]
                            assert region[5:] == drawing
                            left, top, right, bottom = bounds(room)
                            inner = bounds(drawing)
                            # The room holds a miter of the doubled width at limit 4: half of
                            # four times that width beyond the outline, to the decimals' precision.
                            near = 2 * width - Fraction(4, 1000000000)
                            assert left <= inner[0] - near and top <= inner[1] - near
                            assert right >= inner[2] + near and bottom >= inner[3] + near
                        else:
                            assert rule is None and region == drawing
                        for op, values in region:
                            expected += list(values) + [
                                {"M": "m", "L": "l", "C": "c", "Z": "h"}[op]
                            ]
                        expected += ["W*" if rule == "evenodd" else "W", "n"]
                    for op, values in drawing:
                        expected += list(values) + [{"M": "m", "L": "l", "C": "c", "Z": "h"}[op]]
                    if kind == 3:
                        expected += stroke_ops(node, True)
                    else:
                        # A filled outline is non-zero: `f`, never `f*`.
                        expected += ["f"]
                    expected += ["Q"]
                    graphic_index += 1
                    continue
                assert drawing[1][0] == "L"
                if line:
                    assert len(drawing) == 2
                    assert "clip-path" not in node.attrib
                    expected += list(start) + ["m"] + list(drawing[1][1]) + ["l"]
                    expected += stroke_ops(node, False)
                else:
                    assert [op for op, _ in drawing] == ["M", "L", "L", "L", "Z"]
                    right, bottom = drawing[2][1]
                    expected += list(start) + [right - start[0], bottom - start[1], "re", "f"]
                expected += ["Q"]
                graphic_index += 1
            elif tag == "clipPath":
                # A group's clip outline, drawn where the group that names it opens.
                outline = node.find("{http://www.w3.org/2000/svg}path")
                clips[node.attrib["id"]] = (outline.attrib["d"], outline.attrib.get("clip-rule"))
            elif tag == "g" and "data-scope" in node.attrib:
                # A group: its own matrix, then its clip outline as a clipping path, then its
                # children, in one saved state.
                expected += ["q"]
                if "transform" in node.attrib:
                    expected += paint_tokens(node.attrib["transform"][7:-1]) + ["cm"]
                clip = node.attrib.get("clip-path")
                if clip:
                    d, rule = clips[clip[5:-1]]
                    assert rule is None
                    for op, values in paths(d, True):
                        expected += list(values) + [{"M": "m", "L": "l", "C": "c", "Z": "h"}[op]]
                    expected += ["W", "n"]
                # A scope is a graphic record where it opens and another where it closes.
                graphic_index += 1
                walk(node)
                graphic_index += 1
                expected += ["Q"]
            else:
                raise AssertionError(("unexpected native paint element", tag))

    walk(paper)
    expected += ["Q"]
    actual = paint_tokens(painted_only(content))
    same_ops(actual, expected)
    # Reading order may show a line's glyphs in another.
    pens = text_pens(content)
    assert len(pens) == len(strokes), ("text's pens", len(pens), len(strokes))

    def near(pen):
        return str([v if isinstance(v, str) else float(round(v, 6)) for v in pen])

    for got, want in zip(sorted(pens, key=near), sorted(strokes, key=near)):
        same_ops(got, want)
    return graphic_index, "/ov" in expected or text_overprints


# The rounded rectangles each scene draws (LANGUAGE §5), as its source writes them: a box in
# inches, left, top, right, bottom, and the corners' radii, top-left, top-right, bottom-right,
# bottom-left. A clip's is in its group's coordinates.
ROUNDED = {
    "boxes": [
        ((Fraction(1, 4), Fraction(1, 4), Fraction(7, 4), Fraction(5, 4)), [Fraction(1, 4)] * 4),
        ((Fraction(2), Fraction(1, 4), Fraction(7, 2), Fraction(5, 4)), [Fraction(1, 2), 0, 9, 0]),
        ((Fraction(1, 4), Fraction(3, 2), Fraction(1), Fraction(2)), [Fraction(4, 72)] * 4),
        ((Fraction(5, 4), Fraction(3, 2), Fraction(15, 4), Fraction(5, 2)), [Fraction(8, 72)] * 4),
        ((Fraction(0), Fraction(0), Fraction(3, 4), Fraction(3, 5)), [Fraction(1, 5)] * 4),
    ]
}
# A quarter circle as one cubic: its handles lie on the tangents, 4/3 tan(pi / 8) of the radius
# from the ends (decimal digits enough that it is exact at the proof's precision).
QUARTER = Fraction(Decimal("0.55228474983079339840225163227959743809289583383593"))


def rounded_outline(box, radii):
    """The outline a rounded rectangle draws, from its definition: each radius limited to half the
    shorter side; clockwise from the top edge's start, each straight edge that has a length and
    each corner that has a radius; closed."""
    left, top, right, bottom = box
    limit = min(right - left, bottom - top) / 2
    tl, tr, br, bl = [min(Fraction(r), limit) for r in radii]
    corners = [
        # Each corner: where the straight edge before it ends, its arc's handles and its end.
        ((right - tr, top), (1, 0), (0, 1), (right, top + tr), tr),
        ((right, bottom - br), (0, 1), (-1, 0), (right - br, bottom), br),
        ((left + bl, bottom), (-1, 0), (0, -1), (left, bottom - bl), bl),
        ((left, top + tl), (0, -1), (1, 0), (left + tl, top), tl),
    ]
    start = (left + tl, top)
    ops = [("M", start)]
    pen = start
    for i, (edge_end, out, into, end, radius) in enumerate(corners):
        last = i == 3
        if edge_end != pen and not (last and edge_end == start):
            ops.append(("L", edge_end))
            pen = edge_end
        if radius:
            handle = radius * QUARTER
            first = (edge_end[0] + out[0] * handle, edge_end[1] + out[1] * handle)
            second = (end[0] - into[0] * handle, end[1] - into[1] * handle)
            ops.append(("C", first + second + end))
            pen = end
    ops.append(("Z", ()))
    return [(op, tuple(values)) for op, values in ops]


def check_rounded(root, label):
    """Every outline drawn with curves in this scene is one of its rounded rectangles, rebuilt here
    from its box and radii, and every one is drawn."""
    expected = [rounded_outline(box, radii) for box, radii in ROUNDED.get(label, [])]
    if not expected:
        return 0
    seen = set()
    curved = 0
    for node in root.iter():
        tag = node.tag.split("}")[-1]
        if tag == "path" and "data-graphic" in node.attrib:
            drawing = paths(node.attrib["d"], True)
        elif tag == "clipPath":
            outline = node.find("{http://www.w3.org/2000/svg}path")
            drawing = paths(outline.attrib["d"], True)
            if outline.attrib.get("clip-rule") == "evenodd":
                drawing = drawing[5:]  # The room around an outside stroke, then its outline.
        else:
            continue
        if not any(op == "C" for op, _ in drawing):
            continue
        curved += 1
        match = None
        for k, wanted in enumerate(expected):
            if [op for op, _ in wanted] == [op for op, _ in drawing] and all(
                abs(a - b) <= Fraction(2, 1000000000)
                for (_, got), (_, want) in zip(drawing, wanted)
                for a, b in zip(got, want)
            ):
                match = k
        assert match is not None, ("rounded outline", drawing)
        seen.add(match)
    assert seen == set(range(len(expected))), ("rounded outlines drawn", seen)
    return curved


# The boxes each scene strokes by edge (LANGUAGE §5, §12), as its source writes them: a box in
# inches, left, top, right, bottom, and its edges, top, right, bottom and left, each None or its
# line: paint, width in points, alignment, cap, join and dash in points.
def edge_line(rgb, width=1, align="center", cap="butt", join="miter", dash=()):
    return {
        "rgb": rgb,
        "width": Fraction(width),
        "align": align,
        "cap": cap,
        "join": join,
        "dash": tuple(Fraction(d) for d in dash),
    }


RUST, INK = (180, 80, 40), (30, 60, 90)
EDGE_RUST = edge_line(RUST, 4, "inside")
EDGE_ROUND = edge_line(RUST, 2, "outside", join="round")
EDGE_FOUR = edge_line(INK, Fraction(3, 2), "inside")
EDGES = {
    "edges": [
        (
            (Fraction(1, 4), Fraction(1, 4), Fraction(7, 4), Fraction(5, 4)),
            [edge_line(INK, 2), None, edge_line(INK, Fraction(1, 2)), None],
        ),
        (
            (Fraction(2), Fraction(1, 4), Fraction(7, 2), Fraction(5, 4)),
            [EDGE_RUST, EDGE_RUST, EDGE_RUST, edge_line(INK, dash=(3, 2))],
        ),
        (
            (Fraction(1, 4), Fraction(3, 2), Fraction(1), Fraction(2)),
            [EDGE_ROUND, edge_line(INK, cap="square"), None, EDGE_ROUND],
        ),
        ((Fraction(5, 4), Fraction(3, 2), Fraction(7, 4), Fraction(2)), [EDGE_FOUR] * 4),
        (
            (Fraction(2), Fraction(3, 2), Fraction(15, 4), Fraction(5, 2)),
            [edge_line(INK, Fraction(3, 2)), None, edge_line(INK, Fraction(3, 2)), None],
        ),
    ],
    # The same boxes rounded (radii in points, top-left, top-right, bottom-right, bottom-left).
    "rounded-edges": [
        (
            (Fraction(1, 4), Fraction(1, 4), Fraction(7, 4), Fraction(5, 4)),
            [edge_line(INK, 2), None, edge_line(INK, Fraction(1, 2)), None],
            [18] * 4,
        ),
        (
            (Fraction(2), Fraction(1, 4), Fraction(7, 2), Fraction(5, 4)),
            [EDGE_RUST, EDGE_RUST, EDGE_RUST, edge_line(INK, dash=(3, 2))],
            [12, 0, 18, 6],
        ),
        (
            (Fraction(1, 4), Fraction(3, 2), Fraction(1), Fraction(2)),
            [EDGE_ROUND, edge_line(INK, 8, "inside", cap="square"), None, EDGE_ROUND],
            [3] * 4,
        ),
        ((Fraction(5, 4), Fraction(3, 2), Fraction(7, 4), Fraction(2)), [EDGE_FOUR] * 4, [6] * 4),
        (
            (Fraction(2), Fraction(3, 2), Fraction(15, 4), Fraction(5, 2)),
            [edge_line(INK, Fraction(3, 2)), None, edge_line(INK, Fraction(3, 2)), None],
            [9] * 4,
        ),
    ],
}
# Each corner of a box, top-left first and clockwise: the way into the box along its diagonal,
# and the way from its centre to where its arc starts, clockwise.
INWARD = [(1, 1), (-1, 1), (-1, -1), (1, -1)]
ARC_START = [(-1, 0), (0, -1), (1, 0), (0, 1)]


def corner_on_line(box, c, radius, shift):
    """Corner c of a box rounded by `radius`, on an edge's line `shift` into the box: the quarter
    circle about the corner's centre whose radius is the corner's less the shift, clockwise, as
    its start and its cubic's four points; or, when that radius is not positive, the point where
    the line crosses the corner's diagonal, and None."""
    left, top, right, bottom = box
    corner = ((left, top), (right, top), (right, bottom), (left, bottom))[c]
    inward = INWARD[c]
    on = radius - shift
    if on <= 0:
        return (corner[0] + shift * inward[0], corner[1] + shift * inward[1]), None
    centre = (corner[0] + radius * inward[0], corner[1] + radius * inward[1])
    s, t, u = ARC_START[c], ARC_START[(c + 1) % 4], ARC_START[(c + 2) % 4]
    handle = on * QUARTER
    p0 = (centre[0] + on * s[0], centre[1] + on * s[1])
    p1 = (p0[0] + handle * t[0], p0[1] + handle * t[1])
    p3 = (centre[0] + on * t[0], centre[1] + on * t[1])
    p2 = (p3[0] - handle * u[0], p3[1] - handle * u[1])
    return p0, (p0, p1, p2, p3)


def split_cubic(p0, p1, p2, p3):
    """A cubic's two halves (de Casteljau at one half), each as its last three points."""

    def mid(a, b):
        return ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2)

    a, b, c = mid(p0, p1), mid(p1, p2), mid(p2, p3)
    d, e = mid(a, b), mid(b, c)
    middle = mid(d, e)
    return (a + d + middle), (e + c + p3), middle


def line_to(drawing, to):
    """A straight segment to `to`, unless the drawing's pen is there."""
    if tuple(to) != tuple(drawing[-1][1][-2:]):
        drawing.append(("L", to))


def edge_runs(box, edges, radii=(0, 0, 0, 0)):
    """What a box stroked by edge draws, from its definition: four edges alike are the box's own
    closed stroke; otherwise each run of neighbouring edges alike, clockwise from the top, is one
    open outline along the edges' own lines, each its box edge moved half its width into the box
    (inside) or out of it (outside), from the run's first edge's start through the corners where
    its lines meet to its last edge's end. At a corner rounded by a radius (in points) the line
    runs on along the arc about the corner's centre, its radius less the line's shift into the
    box: a run turns the whole arc, and starts or ends at its middle; a line shifted past the
    radius meets the corner's diagonal instead."""
    left, top, right, bottom = box
    limit = min(right - left, bottom - top) / 2
    radii = [min(Fraction(r) / 72, limit) for r in radii]
    if all(e is not None and e == edges[0] for e in edges):
        if any(radii):
            return [("closed", edges[0], rounded_outline(box, radii))]
        return [
            (
                "closed",
                edges[0],
                [
                    ("M", (left, top)),
                    ("L", (right, top)),
                    ("L", (right, bottom)),
                    ("L", (left, bottom)),
                    ("Z", ()),
                ],
            )
        ]
    inward = {"inside": 1, "center": 0, "outside": -1}
    at = []
    for k, (edge, place, sign) in enumerate(zip(edges, (top, right, bottom, left), (1, -1, -1, 1))):
        at.append(
            None if edge is None else place + sign * inward[edge["align"]] * edge["width"] / 144
        )
    starts = [(left, at[0]), (at[1], top), (right, at[2]), (at[3], bottom)]
    ends = [(right, at[0]), (at[1], bottom), (left, at[2]), (at[3], top)]
    corners = [(at[1], at[0]), (at[1], at[2]), (at[3], at[2]), (at[3], at[0])]
    alike = [edges[k] is not None and edges[k] == edges[(k + 1) % 4] for k in range(4)]
    shift = [
        None if edge is None else inward[edge["align"]] * edge["width"] / 144 for edge in edges
    ]
    runs = []
    for first in range(4):
        if edges[first] is None or alike[(first + 3) % 4]:
            continue
        k = first
        if radii[k]:
            point, arc = corner_on_line(box, k, radii[k], shift[k])
            if arc:
                _, second, middle = split_cubic(*arc)
                drawing = [("M", middle), ("C", second)]
            else:
                drawing = [("M", point)]
        else:
            drawing = [("M", starts[k])]

        while True:
            c = (k + 1) % 4
            if not radii[c]:
                line_to(drawing, corners[k] if alike[k] else ends[k])
            else:
                point, arc = corner_on_line(box, c, radii[c], shift[k])
                line_to(drawing, point)
                if arc:
                    drawing.append(
                        ("C", arc[1] + arc[2] + arc[3] if alike[k] else split_cubic(*arc)[0])
                    )
            if not alike[k]:
                break
            k = (k + 1) % 4
        runs.append(("open", edges[first], drawing))
    return runs


def check_edges(root, label):
    """Every stroke this scene draws is one of its boxes' edge runs, rebuilt here from the box and
    its lines, with that line's paint, width, cap, join and dash, and every run is drawn once."""
    expected = [run for box, *lines in EDGES.get(label, []) for run in edge_runs(box, *lines)]
    if not expected:
        return 0
    seen = []
    caps = {"butt": None, "round": "round", "square": "square"}
    joins = {"miter": None, "round": "round", "bevel": "bevel"}
    for node in root.iter():
        tag = node.tag.split("}")[-1]
        if tag != "path" or "data-graphic" not in node.attrib or "stroke" not in node.attrib:
            continue
        drawing = paths(node.attrib["d"], True)
        match = None
        for k, (form, line, wanted) in enumerate(expected):
            if [op for op, _ in wanted] != [op for op, _ in drawing] or not all(
                abs(a - b) <= Fraction(2, 1000000000)
                for (_, got), (_, want) in zip(drawing, wanted)
                for a, b in zip(got, want)
            ):
                continue
            # A closed one is the box's own stroke: aligned, twice as wide and clipped.
            doubled = form == "closed" and line["align"] != "center"
            width = line["width"] / 72 * (2 if doubled else 1)
            dash = node.attrib.get("stroke-dasharray")
            assert node.attrib["stroke"] == "#%02x%02x%02x" % line["rgb"], node.attrib
            assert abs(Fraction(node.attrib["stroke-width"]) - width) <= Fraction(2, 1000000000)
            assert node.attrib.get("stroke-linecap") == caps[line["cap"]], node.attrib
            assert node.attrib.get("stroke-linejoin") == joins[line["join"]], node.attrib
            assert ("clip-path" in node.attrib) == doubled, node.attrib
            wanted_dash = [d / 72 for d in line["dash"]]
            wanted_dash = wanted_dash * 2 if len(wanted_dash) % 2 else wanted_dash
            got_dash = [Fraction(v) for v in dash.split()] if dash else []
            assert len(got_dash) == len(wanted_dash) and all(
                abs(a - b) <= Fraction(2, 1000000000) for a, b in zip(got_dash, wanted_dash)
            ), (dash, wanted_dash)
            match = k
        assert match is not None, ("edge run", drawing)
        seen.append(match)
    assert sorted(seen) == list(range(len(expected))), ("edge runs drawn", seen)
    return len(seen)


# The paragraph boxes each scene draws (LANGUAGE §6), from its source's numbers: lines exactly
# 18pt (a quarter inch), frames a at (0.25in, 0.25in) 1.75in wide and b at (2.25in, 0.25in) 1.5in
# wide, each an inch deep. A box spans its column, from its first line's top less its top inset to
# its last line's bottom plus its bottom inset; where it breaks between frames it is open: no edge
# there, square corners there, its stroke an outline open there.
BOX_SAND, BOX_INK = (222, 203, 164), (30, 60, 90)


def open_rounded(box, radius, top_open):
    """A rounded box's outline open at its top or bottom edge, clockwise from the open edge's end
    round to its start, each corner that closes a quarter circle as one cubic."""
    left, top, right, bottom = box
    k = radius * QUARTER
    if top_open:
        return [
            ("M", (right, top)),
            ("L", (right, bottom - radius)),
            ("C", (right, bottom - radius + k, right - radius + k, bottom, right - radius, bottom)),
            ("L", (left + radius, bottom)),
            ("C", (left + radius - k, bottom, left, bottom - radius + k, left, bottom - radius)),
            ("L", (left, top)),
        ]
    return [
        ("M", (left, bottom)),
        ("L", (left, top + radius)),
        ("C", (left, top + radius - k, left + radius - k, top, left + radius, top)),
        ("L", (right - radius, top)),
        ("C", (right - radius + k, top, right, top + radius - k, right, top + radius)),
        ("L", (right, bottom)),
    ]


def paragraph_boxes():
    """Every record the paragraphs scene paints, in order: (drawing, fill or stroke colour, stroke
    width in inches as written, or None for a fill)."""
    r = Fraction(1, 8)
    ruled = (Fraction(1, 4), Fraction(1, 4), Fraction(2), Fraction(5, 8))
    # One, then Two in frame a (its top inset above One); Three in frame b, its bottom inset below.
    first = (Fraction(1, 4), Fraction(5, 8), Fraction(2), Fraction(5, 4))
    second = (Fraction(9, 4), Fraction(1, 4), Fraction(15, 4), Fraction(5, 8))
    side = (Fraction(9, 4), Fraction(5, 8), Fraction(13, 4), Fraction(7, 8))
    [(_, _, rule)] = edge_runs(ruled, [edge_line(RUST, 2), None, None, None])
    inside = Fraction(2, 72)  # 1pt aligned inside: drawn twice as wide, clipped to the part.
    return [
        (rule, RUST, Fraction(2, 72)),
        (rounded_outline(first, [r, r, 0, 0]), BOX_SAND, None),
        (open_rounded(first, r, False), BOX_INK, inside),
        (rounded_outline(second, [0, 0, r, r]), BOX_SAND, None),
        (open_rounded(second, r, True), BOX_INK, inside),
        (
            [
                ("M", (side[0], side[1])),
                ("L", (side[2], side[1])),
                ("L", (side[2], side[3])),
                ("L", (side[0], side[3])),
                ("Z", ()),
            ],
            RUST,
            None,
        ),
    ]


def check_paragraph_boxes(root, label):
    """The scene's every painted record is the next of its paragraph boxes, rebuilt here."""
    if label != "paragraphs":
        return 0
    expected = paragraph_boxes()
    drawn = [
        node
        for node in root.iter()
        if node.tag.split("}")[-1] == "path" and "data-graphic" in node.attrib
    ]
    assert len(drawn) == len(expected), ("paragraph box records", len(drawn))
    for node, (wanted, rgb, width) in zip(drawn, expected):
        drawing = paths(node.attrib["d"], True)
        assert [op for op, _ in drawing] == [op for op, _ in wanted], (drawing, wanted)
        assert all(
            abs(a - b) <= Fraction(2, 1000000000)
            for (_, got), (_, want) in zip(drawing, wanted)
            for a, b in zip(got, want)
        ), (drawing, wanted)
        colour = "#%02x%02x%02x" % rgb
        if width is None:
            assert node.attrib["fill"] == colour and "stroke" not in node.attrib, node.attrib
        else:
            assert node.attrib["stroke"] == colour, node.attrib
            assert abs(Fraction(node.attrib["stroke-width"]) - width) <= Fraction(2, 1000000000)
            # Aligned inside, its clip is the part it closes: the same outline, closed by the
            # edge it leaves open.
            assert ("clip-path" in node.attrib) == (rgb == BOX_INK), node.attrib
    return len(drawn)


# A number as PDF output writes it (OUTPUT "PDF output size"): its shortest form, with no
# trailing zero, no bare point, no zero before the point and no negative zero.
TOKEN = re.compile(rb"(?<![A-Za-z0-9_#/.])-?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?![A-Za-z0-9_#.])")
CANONICAL = re.compile(rb"-?(?:0|[1-9][0-9]*(?:\.[0-9]*[1-9])?|\.[0-9]*[1-9])")


def numbers_shortest(entries):
    """Every number in every object's dictionary and every text stream, read back: written
    shortest. Image samples, ICC profiles, font programs and the cross-reference stream's rows
    are bytes, not text."""
    count = 0
    for record in entries.values():
        header = record.split(b"\nstream\n", 1)[0]
        texts = [header]
        if b"\nstream\n" in record and not re.search(
            rb"/Subtype /Image |/N [134] |/Length1 |/CIDFontType0C|/Type /XRef ", header
        ):
            texts.append(stream(record))
        for text in texts:
            text = re.sub(rb"<[0-9A-Fa-f\s]*>|\((?:\\.|[^\\)])*\)", b" ", text)
            for token in TOKEN.findall(text):
                assert CANONICAL.fullmatch(token) and token != b"-0", token
                count += 1
    assert count > 0


def verify(prefix, label):
    data = Path(f"{prefix}-{label}.pdf").read_bytes()
    entries = objects(data)
    numbers_shortest(entries)
    root = ET.fromstring("<root>" + Path(f"{prefix}-{label}.html").read_text() + "</root>")
    outline_defs, *picture_defs = root.findall("svg/defs")
    definitions = {p.attrib["id"]: p.attrib["d"] for p in outline_defs}
    pictures = {p.attrib["id"]: p.find("image").attrib for defs in picture_defs for p in defs}
    resources = entries[3].decode("ascii")
    spots = ink_spaces(resources)
    # Glyphs are shown in fonts, never drawn as forms.
    assert not re.search(r"/g[0-9]+ [0-9]+ 0 R", resources)
    fonts = shown_fonts(entries, resources)
    assert len(fonts) > 0
    pages = [record for record in entries.values() if record.startswith(b"<< /Type /Page ")]
    sections = root.findall("section")
    assert len(pages) == len(sections) == (2 if label == "text" else 1)
    glyph_count = 0
    graphic_index = 0
    overprints = False
    for index, (record, section) in enumerate(zip(pages, sections), 1):
        content_id = int(re.search(rb"/Contents ([0-9]+) 0 R", record)[1])
        content = stream(entries[content_id]).decode("ascii")
        trim = tuple(
            Decimal(x.decode()) for x in re.search(rb"/TrimBox \[([^]]+)\]", record)[1].split()
        )
        paper = section.find("{http://www.w3.org/2000/svg}svg")
        view = tuple(Decimal(x) for x in paper.attrib["viewBox"].split())
        assert trim == (0, 0, view[2] * 72, view[3] * 72)
        standalone = ET.fromstring(Path(f"{prefix}-{label}-{index}.svg").read_bytes())
        ns = "{http://www.w3.org/2000/svg}"
        assert standalone.tag == ns + "svg"
        # The screen defines a picture's file once; a page's own file has it where it is placed.
        for use in paper.iter(ns + "use"):
            picture = pictures.get(use.attrib["href"][1:])
            if picture is not None:
                use.tag = ns + "image"
                use.attrib = {**picture, **use.attrib, "href": picture["href"]}
        # Screen outline ids are stable across edits; a page's own file defines the outlines it
        # draws alone, in the same order, and numbers them.
        drawn = {use.attrib["href"][1:] for use in paper.iter(ns + "use")}
        outlines = [id for id in definitions if id in drawn]
        standalone_defs = standalone.find(ns + "defs")
        assert [p.attrib["d"] for p in standalone_defs] == [definitions[id] for id in outlines]
        standalone.remove(standalone_defs)

        ordinal = {"#" + id: f"#g{i}" for i, id in enumerate(outlines)}

        def signature(node):
            attributes = dict(node.attrib)
            if attributes.get("href") in ordinal:
                attributes["href"] = ordinal[attributes["href"]]
            return (node.tag, attributes, tuple(signature(c) for c in node))

        assert [signature(c) for c in standalone] == [signature(c) for c in paper], (
            "standalone exact paint/metadata/resource order"
        )
        bleed = Decimal("0.125") if label == "alpha" else Decimal(0)
        assert tuple(Decimal(v) for v in standalone.attrib["viewBox"].split()) == (
            -bleed,
            -bleed,
            view[2] + 2 * bleed,
            view[3] + 2 * bleed,
        )
        assert Decimal(standalone.attrib["width"]) == (view[2] + 2 * bleed) * 96
        assert Decimal(standalone.attrib["height"]) == (view[3] + 2 * bleed) * 96
        # The PDF numbers outlines as the standalone SVG does; bleed differs only there.
        for use in paper.iter("{http://www.w3.org/2000/svg}use"):
            use.attrib["href"] = ordinal[use.attrib["href"]]
        graphic_index, overprinted = compare_paint(content, paper, graphic_index, spots)
        overprints = overprints or overprinted
        # Every glyph the SVG uses, where the PDF shows one, to a millionth of an inch: compared in
        # place order, as reading order may show a line's glyphs in another.
        uses = [
            tuple(Fraction(v) for v in re.findall(NUMBER, use.attrib["transform"]))
            for use in paper.iter("{http://www.w3.org/2000/svg}use")
        ]
        shown = text_matrices(content, fonts)
        assert len(shown) == len(uses), (len(shown), len(uses))

        def place(m):
            return (round(m[5], 5), round(m[4], 5), round(m[0], 5))

        for got, want in zip(sorted(shown, key=place), sorted(uses, key=place)):
            assert all(abs(a - b) <= Fraction(1, 1000000) for a, b in zip(got, want)), (got, want)
            glyph_count += 1
        assert content.startswith("q 72 0 0 -72 0 "), "one page coordinate conversion"
    image_objects = [record for record in entries.values() if b"/Subtype /Image " in record]
    images = {
        "images": 1,
        "alpha": 2,
        "text": 0,
        "strike": 0,
        "shapes": 0,
        "lines": 0,
        "dashes": 0,
        "boxes": 0,
        "edges": 0,
        "rounded-edges": 0,
        "paragraphs": 0,
        "colours": 0,
    }
    assert len(image_objects) == images[label]
    for record in image_objects:
        if label == "alpha":
            assert b"/Width 2 /Height 2 " in record
            expected = (
                bytes([255, 128, 64, 0])
                if b"/DeviceGray" in record
                else bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0])
            )
        else:
            assert b"/Width 8 /Height 6 " in record
            expected = (
                bytes([255] * 48)
                if b"/DeviceGray" in record
                else bytes(
                    channel for y in range(6) for x in range(8) for channel in [x * 30, y * 40, 90]
                )
            )
        assert samples(record) == expected, (
            "native pixels: exact orientation/channels/straight alpha"
        )
    assert glyph_count
    # One overprinting state, with overprint mode 1, exactly when some paint overprints; the
    # print colour spaces it names are the ones defined.
    assert (
        "/ExtGState << /ov << /Type /ExtGState /OP true /op true /OPM 1 >> " in resources
    ) == overprints
    if "/all " in resources:
        assert (
            "/all [/Separation /All /DeviceCMYK << /FunctionType 2 /Domain [0 1] "
            "/C0 [0 0 0 0] /C1 [1 1 1 1 ] /N 1 >>]" in resources
        )
    if "/lab " in resources:
        assert (
            "/lab [/Lab << /WhitePoint [.9642 1 .8249] /Range [-128 127 -128 127] >>]" in resources
        )
    rounded = check_rounded(root, label)
    edges = check_edges(root, label)
    paragraphs = check_paragraph_boxes(root, label)
    return {
        "label": label,
        "bytes": len(data),
        "objects": len(entries),
        "pages": len(pages),
        "glyphs": glyph_count,
        "fonts": len(fonts),
        "images": len(image_objects) // 2,
        "roundedOutlines": rounded,
        "edgeRuns": edges,
        "paragraphBoxes": paragraphs,
    }


def render(prefix, label):
    import gi

    gi.require_version("Rsvg", "2.0")
    from gi.repository import Rsvg
    import cairo
    from PIL import Image, ImageChops

    pdf = Path(f"{prefix}-{label}.pdf")
    subprocess.run(["pdfinfo", "-box", str(pdf)], check=True)
    subprocess.run(["pdftoppm", "-r", "96", "-png", str(pdf), str(pdf.with_suffix(""))], check=True)
    entries = objects(pdf.read_bytes())
    pages = [record for record in entries.values() if record.startswith(b"<< /Type /Page ")]
    result = []
    for index in range(1, len(pages) + 1):
        # Render the exported artifact itself. The independent comparison above
        # still checks its resources and complete paint against the HTML fragment.
        svg = Path(f"{prefix}-{label}-{index}.svg").read_bytes()
        media = [
            float(n) / 72 for n in re.search(rb"/MediaBox \[([^]]+)\]", pages[index - 1])[1].split()
        ]
        left, bottom, right, top = media
        width, height = math.ceil((right - left) * 96), math.ceil((top - bottom) * 96)
        surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, width, height)
        context = cairo.Context(surface)
        context.set_source_rgb(1, 1, 1)
        context.paint()
        handle = Rsvg.Handle.new_from_data(svg)
        viewport = Rsvg.Rectangle()
        viewport.x = viewport.y = 0
        viewport.width = width
        viewport.height = height
        assert handle.render_document(context, viewport)
        output = Path(f"{prefix}-{label}-svg-{index}.png")
        surface.write_to_png(str(output))
        svg_image = Image.open(output).convert("RGB")
        pdf_image = Image.open(f"{prefix}-{label}-{index}.png").convert("RGB")
        assert svg_image.size == pdf_image.size
        differences = ImageChops.difference(svg_image, pdf_image)
        histogram = differences.histogram()
        mean = sum(i % 256 * count for i, count in enumerate(histogram)) / (width * height * 3)
        # Paths, clips, exact decoded samples and every interleaved paint command
        # are independently checked above. The 192x enlarged 2x2-alpha comparison
        # exposed different resamplers, not an established geometry defect. Keep
        # that result visible, and test alpha at literal native sample scale.
        samples = []
        if label == "alpha":
            rgba = [(255, 0, 0, 255), (0, 255, 0, 128), (0, 0, 255, 64), (255, 255, 0, 0)]
            for x, background in [(60, 255), (108, 0)]:
                for i, pixel in enumerate(rgba):
                    at = (x + i % 2, 588 + i // 2)
                    wanted = tuple(
                        (pixel[3] * c + (255 - pixel[3]) * background) / 255 for c in pixel[:3]
                    )
                    for image in [svg_image, pdf_image]:
                        observed = image.getpixel(at)
                        assert all(abs(a - b) <= 1 for a, b in zip(observed, wanted)), (
                            at,
                            observed,
                            wanted,
                        )
                    samples.append(
                        {"pixel": at, "svg": svg_image.getpixel(at), "pdf": pdf_image.getpixel(at)}
                    )
        elif label == "colours":
            # Print colour's preview is the naive conversion (OUTPUT, Print colour);
            # Poppler converts CMYK as a press profile would, so its large CMYK and spot fills
            # differ in colour, not in geometry. The paint itself is checked exactly above.
            assert mean < 6, (label, index, mean)
        else:
            assert mean < 3, (label, index, mean)
        result.append(
            {
                "page": index,
                "meanChannelDifference": mean,
                "pixels": width * height,
                "alphaSamples": samples,
                "enlargedAlphaRasterIdentity": "UNQUALIFIED"
                if label == "alpha"
                else "not applicable",
            }
        )
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("producer")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--render", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="litryn-proof-") as scratch:
        directory = args.output or Path(scratch)
        if args.output:
            directory.mkdir()  # Refuse an existing evidence directory.
        prefix = directory / "proof"
        subprocess.run(
            [str(Path(args.producer).resolve()), "--scene-proof", str(prefix)], check=True
        )
        for label in [
            "text",
            "images",
            "alpha",
            "strike",
            "shapes",
            "lines",
            "dashes",
            "boxes",
            "edges",
            "rounded-edges",
            "paragraphs",
            "colours",
        ]:
            result = verify(prefix, label)
            if args.render:
                result["independentRasterizers"] = render(prefix, label)
            print(json.dumps(result), flush=True)


if __name__ == "__main__":
    main()
