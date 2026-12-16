#!/usr/bin/env python3
"""Offline compiler of the line-breaking word lists into packs; never called by CMake.

docs/TEXT_COMPOSITION.md "Dictionary line breaking": ICU's word lists, vendored unmodified with
ICU's LICENSE, each compiled into one pack per script beside the hyphenation packs, and a C fixture
of sample texts segmented by the reference segmenter below, which reads the word lists, never a
pack.
"""

from __future__ import annotations
import argparse
import hashlib
import json
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "dependencies/line-dictionaries"
PACKS = ROOT / "dependencies/hyphenation/packs"
FIXTURE = ROOT / "tests/line_dictionary_cases.h"
TAG = "release-78.3"
PIN = "21d1eb0f306e1141c10931e914dfc038c06121da"
MAGIC = b"LTRNWORD"
PACK_VERSION = 1
U32 = (1 << 32) - 1
# Each script's letters, and the joiners its words may hold (Khmer and Myanmar write ZWNJ/ZWJ).
SCRIPTS = {
    "thai": [(0x0E00, 0x0E7F)],
    "laoo": [(0x0E80, 0x0EFF)],
    "khmr": [(0x1780, 0x17FF), (0x19E0, 0x19FF)],
    "mymr": [(0x1000, 0x109F), (0xA9E0, 0xA9FF), (0xAA60, 0xAA7F)],
}
JOINERS = {0x200C, 0x200D}
# Marks a break never comes before (TEXT_COMPOSITION "Dictionary line breaking", Opportunities).
REPETITION = {0x0E2F, 0x0E46, 0x0EAF, 0x0EC6}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def words(raw, script):
    """The list's words (a leading BOM, `#` comment rows and surrounding whitespace dropped)."""
    text = raw.decode("utf-8", errors="strict")
    require(text.endswith("\n") and "\r" not in text and "\0" not in text, "LF rows, no NUL")
    text = text.removeprefix("﻿")
    result = []
    for row in text[:-1].split("\n"):
        row = row.strip()
        if not row or row.startswith("#"):
            continue
        require(not any(c.isspace() for c in row), "a word holds a space")
        require(
            all(
                any(lo <= ord(c) <= hi for lo, hi in SCRIPTS[script]) or ord(c) in JOINERS
                for c in row
            ),
            "a word holds a scalar of another script: " + row,
        )
        require(unicodedata.normalize("NFC", row) == row, "a word is not NFC: " + row)
        result.append(row)
    require(len(result) == len(set(result)), "a word is listed twice")
    return sorted(result)


def varint(value):
    require(isinstance(value, int) and 0 <= value <= U32, "varint range")
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def trie(entries):
    """The words' trie in breadth-first order: each node (terminal, sorted child symbols), so the
    k-th edge of the order leads to node k + 1."""
    root = {}
    for word in entries:
        node = root
        for c in word:
            node = node.setdefault(ord(c), {})
        node[None] = True
    nodes, edges, queue, at = [], [], [root], 0
    while at < len(queue):
        node = queue[at]
        children = sorted(k for k in node if k is not None)
        nodes.append((len(children), None in node))
        for k in children:
            edges.append(k)
            queue.append(node[k])
        at += 1
    return nodes, edges


def pack_bytes(p, entries):
    """The pack (TEXT_COMPOSITION "Dictionary line breaking", Packs)."""
    alphabet = sorted({ord(c) for w in entries for c in w})
    index = {c: i + 1 for i, c in enumerate(alphabet)}
    out = bytearray(MAGIC)
    out += varint(PACK_VERSION)
    for text in (p["script"], p["license"]):
        raw = text.encode("ascii")
        out += varint(len(raw)) + raw
    out += varint(len(alphabet))
    previous = 0
    for c in alphabet:
        out += varint(c - previous)
        previous = c
    nodes, edges = trie(entries)
    out += varint(len(nodes))
    for count, terminal in nodes:
        out += varint(count << 1 | terminal)
    for symbol in edges:
        out += varint(index[symbol])
    stats = dict(
        words=len(entries),
        longest=max(len(w) for w in entries),
        alphabet_size=len(alphabet),
        trie_nodes=len(nodes),
    )
    raw = bytes(out) + hashlib.sha256(out).digest()
    stats.update(pack_bytes=len(raw), pack_sha256=hashlib.sha256(raw).hexdigest())
    return raw, stats


def graphemes(text):
    """Extended grapheme boundaries of these scripts' text, as offsets in scalars: a break before
    every scalar but a combining mark, a joiner, or Thai and Lao SARA AM (UAX #29 Extend and
    SpacingMark). The C test checks every fixture's boundaries against utf8proc's."""
    result = [0]
    for i, c in enumerate(text[1:], 1):
        if unicodedata.category(c) in ("Mn", "Mc", "Me") or ord(c) in JOINERS | {0x0E33, 0x0EB3}:
            continue
        result.append(i)
    return result + [len(text)]


def segment(lexicon, longest, text):
    """The reference segmentation (TEXT_COMPOSITION "Dictionary line breaking", Segmentation),
    written over the word set: of all segmentations into words and single unknown graphemes, the
    fewest unknown graphemes, then the fewest pieces, then the first differing boundary furthest
    along; unknown graphemes merged. The boundaries between pieces, in scalars."""
    bounds = graphemes(text)
    n = len(bounds) - 1
    best = [None] * (n + 1)
    best[n] = (0, 0)
    step = [None] * (n + 1)
    for i in range(n - 1, -1, -1):
        options = [((1 + best[i + 1][0], 1 + best[i + 1][1]), i + 1, False)]
        for j in range(i + 1, n + 1):
            if bounds[j] - bounds[i] > longest:
                break
            if text[bounds[i] : bounds[j]] in lexicon:
                options.append(((best[j][0], 1 + best[j][1]), j, True))
        cost = min(o[0] for o in options)
        best[i] = cost
        step[i] = max((o for o in options if o[0] == cost), key=lambda o: o[1])
    pieces, i = [], 0
    while i < n:
        _, j, word = step[i]
        if not word and pieces and not pieces[-1][2]:
            pieces[-1] = (pieces[-1][0], j, False)
        else:
            pieces.append((i, j, word))
        i = j
    return [bounds[a] for a, _, _ in pieces[1:] if ord(text[bounds[a]]) not in REPETITION]


def fixture_header(cases, lexicons):
    lines = [
        "/* Generated by tools/compile_line_dictionary.py from tests/line_dictionary_cases.json and",
        " * the word lists (the reference segmenter, which reads no pack). Do not edit. */",
        "static const struct line_dictionary_case",
        "{",
        "    const char *script, *text;",
        "    size_t count, breaks[64];",
        "} line_dictionary_cases[] = {",
    ]
    for case in cases:
        lexicon, longest = lexicons[case["script"]]
        text = case["text"]
        positions = [len(text[:i].encode("utf-8")) for i in segment(lexicon, longest, text)]
        require(case["pieces"] == pieces_of(text, positions), "segmentation drift: " + text)
        require(len(positions) <= 64, "fixture capacity")
        escaped = "".join("\\%03o" % c for c in text.encode("utf-8"))
        values = ", ".join(map(str, positions)) or "0"
        lines.append(
            '    {"%s", "%s", %d, {%s}},' % (case["script"], escaped, len(positions), values)
        )
    lines.append("};")
    return ("\n".join(lines) + "\n").encode()


def pieces_of(text, positions):
    raw = text.encode("utf-8")
    edges = [0] + positions + [len(raw)]
    return [raw[a:b].decode("utf-8") for a, b in zip(edges, edges[1:])]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="regenerate in memory and compare")
    parser.add_argument(
        "--audit", action="store_true", help="verify pins and hashes only, without regeneration"
    )
    parser.add_argument(
        "--show", metavar="TEXT", help="print the reference pieces of TEXT (the fixture's pieces)"
    )
    args = parser.parse_args()
    m = json.loads((DATA / "manifest.json").read_text())
    require(
        (m["format_version"], m["tag"], m["commit"]) == (PACK_VERSION, TAG, PIN),
        "unreviewed format or upstream pin",
    )
    require(
        hashlib.sha256((DATA / m["license_file"]).read_bytes()).hexdigest() == m["license_sha256"],
        "licence hash mismatch",
    )
    require(
        [p["script"] for p in m["packs"]] == sorted(SCRIPTS), "pack scripts differ from the table"
    )
    vendored = {f.name for f in DATA.iterdir() if f.is_file()}
    require(
        vendored == {p["file"] for p in m["packs"]} | {m["license_file"], "manifest.json"},
        "vendored file set differs",
    )
    lexicons = {}
    for p in m["packs"]:
        raw = (DATA / p["file"]).read_bytes()
        require(hashlib.sha256(raw).hexdigest() == p["sha256"], "upstream hash: " + p["file"])
        if args.audit:
            packed = (PACKS / (p["script"] + ".words")).read_bytes()
            require(
                hashlib.sha256(packed).hexdigest() == p["pack"]["pack_sha256"]
                and len(packed) == p["pack"]["pack_bytes"],
                "pack hash drift: " + p["script"],
            )
            continue
        entries = words(raw, p["script"])
        lexicons[p["script"]] = (set(entries), max(len(w) for w in entries))
        packed, stats = pack_bytes(p, entries)
        path = PACKS / (p["script"] + ".words")
        if args.check:
            require(p["pack"] == stats, "pack manifest drift: " + p["script"])
            require(path.read_bytes() == packed, "regeneration differs: " + path.name)
        elif not args.show:
            path.write_bytes(packed)
            p["pack"] = stats
    require(
        {f.name for f in PACKS.glob("*.words")} == {p["script"] + ".words" for p in m["packs"]},
        "pack file set differs",
    )
    if args.audit:
        print("PASS audited word list and pack hashes and file sets")
        return
    if args.show:
        for script, (lexicon, longest) in lexicons.items():
            if any(any(lo <= ord(c) <= hi for lo, hi in SCRIPTS[script]) for c in args.show):
                print(
                    json.dumps(
                        pieces_of(
                            args.show,
                            [
                                len(args.show[:i].encode("utf-8"))
                                for i in segment(lexicon, longest, args.show)
                            ],
                        ),
                        ensure_ascii=False,
                    )
                )
        return
    cases = json.loads((ROOT / "tests/line_dictionary_cases.json").read_text())
    fixture = fixture_header(cases, lexicons)
    if args.check:
        require(FIXTURE.read_bytes() == fixture, "compiled fixture drift")
        print("PASS line dictionary packs, manifest and fixture regenerate identically")
    else:
        FIXTURE.write_bytes(fixture)
        (DATA / "manifest.json").write_text(json.dumps(m, indent=2, ensure_ascii=False) + "\n")


if __name__ == "__main__":
    main()
