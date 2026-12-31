#!/usr/bin/env python3
"""Offline compiler for individually audited Liang sources; never called by CMake."""

from __future__ import annotations
import argparse
import hashlib
import json
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "dependencies/hyphenation"
PIN = "bf00fcd3fda64ff2d4325744083b6c97b9f02755"
U32 = (1 << 32) - 1


def require(condition, message):
    if not condition:
        raise ValueError(message)


def scalar(c):
    return isinstance(c, int) and 0 < c <= 0x10FFFF and not 0xD800 <= c <= 0xDFFF


def rows(raw):
    text = raw.decode("utf-8", errors="strict")
    require(
        text.endswith("\n") and "\r" not in text and "\0" not in text,
        "expected LF rows and final LF, no NUL",
    )
    result = text[:-1].split("\n")
    require(
        all(result) and all(not any(c.isspace() for c in row) for row in result),
        "empty row or whitespace",
    )
    return result


def patterns(raw, alphabet):
    """The patterns, but those over the hyphen-minus: an explicit hyphen already breaks the line, and
    is never a letter of a word (docs/TEXT_COMPOSITION.md "Alphabets")."""
    result = {}
    for row in rows(raw):
        if "-" in row:
            continue
        symbols, weights, digit = [], [0], False
        for c in row:
            if "0" <= c <= "9":
                require(not digit, "adjacent digits are not a weight in 0..9")
                weights[-1] = ord(c) - 48
                digit = True
            else:
                symbol = 0 if c == "." else ord(c)
                require(symbol == 0 or symbol in alphabet, "unsupported pattern symbol")
                symbols.append(symbol)
                weights.append(0)
                digit = False
        key = tuple(symbols)
        require(key and any(key), "empty effective pattern")
        require(
            all(c or i in (0, len(key) - 1) for i, c in enumerate(key)), "interior boundary marker"
        )
        require(key not in result or result[key] == weights, "conflicting duplicate pattern")
        result[key] = weights  # Semantically identical duplicates deduplicate.
    return sorted(result.items())


def exceptions(raw, fold):
    """The exception words, each letter folded as the matcher folds it (`War-sza-wa` is `warszawa`)."""
    result = {}
    if raw is None:
        return []
    for row in rows(raw):
        word, breaks = [], []
        for c in row:
            if c == "-":
                require(word and (not breaks or breaks[-1] < len(word)), "invalid exception break")
                breaks.append(len(word))
            else:
                require(ord(c) in fold, "unsupported exception symbol")
                word.append(fold[ord(c)])
        require(word and (not breaks or breaks[-1] < len(word)), "empty word or trailing break")
        key = tuple(word)
        require(key not in result or result[key] == breaks, "conflicting duplicate exception")
        result[key] = breaks
    return sorted(result.items())


def capitals_folded(alphabet, mapping):
    """`hyphenate-capitalized: false` reads a capital as the case map's: it folds exactly the
    capitals (Unicode Lu or Lt) of the alphabet's letters to them."""
    capitals = {a for a, _ in mapping}
    require(
        all(unicodedata.category(chr(a)) in ("Lu", "Lt") for a, b in mapping if a != b),
        "a case-map capital that is not Lu or Lt",
    )
    require(
        all(
            len(u) != 1 or u == chr(c) or ord(u) in capitals
            for c in alphabet
            for u in (chr(c).upper(), chr(c).title())
        ),
        "missing capital",
    )


def compile_pack(p, source):
    alphabet = p["alphabet"]
    require(
        alphabet == sorted(set(alphabet)) and all(scalar(c) for c in alphabet), "invalid alphabet"
    )
    require(
        all(c > 127 or 97 <= c <= 122 or c == 39 for c in alphabet),
        "unexpected ASCII alphabet syntax",
    )
    mapping = p["case_map"]
    require(
        mapping == sorted(mapping) and len({a for a, _ in mapping}) == len(mapping),
        "invalid case-map order",
    )
    require(all(scalar(a) and b in alphabet for a, b in mapping), "invalid scalar mapping")
    require(all([c, c] in mapping for c in alphabet), "missing identity mapping")
    capitals = {a for a, _ in mapping}
    require(all(c - 32 in capitals for c in alphabet if 97 <= c <= 122), "missing ASCII capital")
    capitals_folded(alphabet, mapping)
    require(p["license"].isascii() and p["license"].isprintable(), "licence identifier")
    require(0 < p["left_min"] <= U32 and 0 < p["right_min"] <= U32, "invalid minima")
    pats = patterns(source["pat"], set(alphabet))
    exc = exceptions(source.get("hyp"), dict(mapping))
    require(
        {c for key, _ in pats for c in key if c} | {c for word, _ in exc for c in word}
        == set(alphabet),
        "alphabet differs from audited patterns and exceptions",
    )
    # Canonical numeric lexicographic pattern insertion, flat trie allocation order.
    nodes = [{"edges": {}, "weights": []}]
    for symbols, weights in pats:
        at = 0
        for c in symbols:
            edges = nodes[at]["edges"]
            if c not in edges:
                edges[c] = len(nodes)
                nodes.append({"edges": {}, "weights": []})
            at = edges[c]
        nodes[at]["weights"] = weights
    flat, edges, weights = [], [], []
    for node in nodes:
        flat.append([len(edges), len(node["edges"]), len(weights), len(node["weights"])])
        edges.extend(sorted(node["edges"].items()))
        weights.extend(node["weights"])
    words, breaks, records = [], [], []
    for word, positions in exc:
        records.append([len(words), len(word), len(breaks), len(positions)])
        words.extend(word)
        breaks.extend(positions)
    result = dict(
        nodes=flat,
        edges=edges,
        weights=weights,
        exception_words=words,
        exception_breaks=breaks,
        exceptions=records,
        mapping=mapping,
        depth=max(len(s) for s, _ in pats),
        patterns=pats,
        parsed_exceptions=exc,
        dropped=sum(1 for row in rows(source["pat"]) if "-" in row),
    )
    validate(result, alphabet)
    return result


def validate(d, alphabet):
    """Generator-side typed-array invariants; no reusable runtime blob is exposed."""
    for key in (
        "nodes",
        "edges",
        "weights",
        "exceptions",
        "exception_words",
        "exception_breaks",
        "mapping",
    ):
        require(len(d[key]) <= U32, "section count overflow")
    require(d["nodes"] and 0 < d["depth"] <= U32 - 3, "invalid root/depth")
    depths = {0: 0}
    edge_at = weight_at = 0
    for i, (first, count, wfirst, wcount) in enumerate(d["nodes"]):
        require(
            all(isinstance(x, int) and 0 <= x <= U32 for x in (first, count, wfirst, wcount)),
            "node field overflow",
        )
        require(first == edge_at and count <= len(d["edges"]) - first, "node edge range")
        require(wfirst == weight_at and wcount <= len(d["weights"]) - wfirst, "node weight range")
        require(i in depths and (wcount == 0 or wcount == depths[i] + 1), "weight program length")
        previous = -1
        for symbol, child in d["edges"][first : first + count]:
            require(symbol == 0 or symbol in alphabet, "invalid edge symbol")
            require(symbol > previous, "unsorted/duplicate edges")
            require(i < child < len(d["nodes"]) and child not in depths, "invalid child")
            depths[child] = depths[i] + 1
            previous = symbol
        edge_at += count
        weight_at += wcount
    require(edge_at == len(d["edges"]) and weight_at == len(d["weights"]), "unreferenced data")
    require(max(depths.values()) == d["depth"], "wrong maximum depth")
    require(all(isinstance(w, int) and 0 <= w <= 9 for w in d["weights"]), "invalid weight")
    previous = ()
    word_at = break_at = 0
    for first, length, bfirst, count in d["exceptions"]:
        require(
            first == word_at and 0 < length <= len(d["exception_words"]) - first,
            "exception word range",
        )
        require(
            bfirst == break_at and 0 <= count <= len(d["exception_breaks"]) - bfirst,
            "exception break range",
        )
        word = tuple(d["exception_words"][first : first + length])
        positions = d["exception_breaks"][bfirst : bfirst + count]
        require(all(c in alphabet for c in word) and word > previous, "invalid/unsorted exception")
        require(
            positions == sorted(set(positions)) and all(0 < b < length for b in positions),
            "exception break",
        )
        previous = word
        word_at += length
        break_at += count
    require(
        word_at == len(d["exception_words"]) and break_at == len(d["exception_breaks"]),
        "unreferenced exception data",
    )
    mapping = d["mapping"]
    require(
        mapping == sorted(mapping) and len({a for a, _ in mapping}) == len(mapping), "mapping order"
    )
    require(all(scalar(a) and b in alphabet for a, b in mapping), "invalid alphabet mapping")


def reference(p, d, word):
    """Independent direct source-pattern scan. Does not traverse compiled nodes."""
    mapping = dict(p["case_map"])
    folded = tuple(mapping[ord(c)] for c in word)
    exception = next(
        (positions for key, positions in d["parsed_exceptions"] if key == folded), None
    )
    if exception is not None:
        allowed = exception
    else:
        text = (0, *folded, 0)
        scores = [0] * (len(text) + 1)
        for pattern, weights in d["patterns"]:
            for at in range(len(text) - len(pattern) + 1):
                if text[at : at + len(pattern)] == pattern:
                    for i, weight in enumerate(weights):
                        scores[at + i] = max(scores[at + i], weight)
        allowed = [i for i in range(1, len(word)) if scores[i + 1] % 2]
    return [i for i in allowed if i >= p["left_min"] and len(word) - i >= p["right_min"]]


def logical_reference(p, d, text):
    """Source-pattern oracle for scalar alphabet/SHY fixtures, with UTF-8 ranges.

    No trie or production scanner is used. Unsupported scalars delimit these
    fixtures; stored multi-scalar EGC behavior is separately tested in C.
    """
    alphabet = dict(p["case_map"])
    words, current, byte = [], [], 0
    for c in text:
        end = byte + len(c.encode("utf-8"))
        if c == "\u00ad":
            pass
        elif ord(c) in alphabet:
            current.append((c, byte, end))
        else:
            if current:
                words.append(current)
                current = []
        byte = end
    if current:
        words.append(current)
    return [
        [word[0][1], word[-1][2] - word[0][1], word[i][1]]
        for word in words
        for i in reference(p, d, "".join(c for c, _, _ in word))
    ]


MAGIC = b"LTRNHYPH"
PACK_VERSION = 1


def varint(value):
    require(isinstance(value, int) and 0 <= value <= U32, "varint range")
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def pack_bytes(p, d):
    """The pack file (docs/TEXT_COMPOSITION.md "Pack format"): the trie in breadth-first order,
    so the k-th edge leads to node k + 1 and edges carry only their symbols."""
    alphabet = p["alphabet"]
    index = {c: i + 1 for i, c in enumerate(alphabet)}
    out = bytearray(MAGIC)
    out += varint(PACK_VERSION)
    for text in (p["language"], p["license"]):
        raw = text.encode("ascii")
        out += varint(len(raw)) + raw
    out += varint(p["left_min"]) + varint(p["right_min"])
    out += varint(len(alphabet))
    previous = 0
    for c in alphabet:
        out += varint(c - previous)
        previous = c
    out += varint(len(d["mapping"]))
    previous = 0
    for scalar, symbol in d["mapping"]:
        out += varint(scalar - previous) + varint(index[symbol])
        previous = scalar
    # Breadth-first renumbering of the generator's trie.
    nodes, edges = d["nodes"], d["edges"]
    order, at = [0], 0
    while at < len(order):
        first, count = nodes[order[at]][0], nodes[order[at]][1]
        order.extend(child for _, child in edges[first : first + count])
        at += 1
    require(len(order) == len(nodes), "unreachable trie node")
    out += varint(len(order))
    for node in order:
        out += varint(nodes[node][1] << 1 | (1 if nodes[node][3] else 0))
    for node in order:
        first, count = nodes[node][0], nodes[node][1]
        for symbol, _ in edges[first : first + count]:
            out += varint(index[symbol] if symbol else 0)
    for node in order:
        first, count = nodes[node][2], nodes[node][3]
        out += bytes(d["weights"][first : first + count])
    out += varint(len(d["exceptions"]))
    for first, length, bfirst, count in d["exceptions"]:
        out += varint(length)
        for c in d["exception_words"][first : first + length]:
            out += varint(index[c])
        out += varint(count)
        for b in d["exception_breaks"][bfirst : bfirst + count]:
            out += varint(b)
    return bytes(out) + hashlib.sha256(out).digest()


def load(audit=False, generate=False):
    m = json.loads((DATA / "manifest.json").read_text())
    require(
        (m["format_version"], m["generator_version"], m["commit"], m["snapshot"])
        == (3, 3, PIN, "CTAN-2026.02.21"),
        "unreviewed format/generator/upstream pin",
    )
    tags = [p["language"] for p in m["packs"]]
    require(tags == sorted(set(tags)), "pack languages unsorted or repeated")
    held = {entry["language"] for entry in m["deferred"] + m["excluded"]}
    require(not held & set(tags), "a deferred or excluded language has a pack")
    expected = {s["file"] for p in m["packs"] for s in p["sources"]}
    actual = {str(f.relative_to(DATA)) for f in DATA.glob("*/upstream/**/*") if f.is_file()}
    require(actual == expected, "retained upstream file set differs")
    for p in m["packs"]:
        for name in ("LICENSE", "NOTICE"):
            require(
                p["license_file" if name == "LICENSE" else "notice"] == p["language"] + "/" + name
                and (DATA / p["language"] / name).is_file(),
                "pack licence or notice missing: " + p["language"],
            )
    for name in m["licences"].values():
        require((DATA / name).is_file(), "licence text missing: " + name)
    # The word lists beside the packs are tools/compile_line_dictionary.py's.
    packs = {
        str(f.relative_to(DATA))
        for f in (DATA / "packs").glob("*")
        if f.is_file() and f.suffix != ".words"
    }
    require(generate or packs == {p["pack_file"] for p in m["packs"]}, "pack file set differs")
    result = []
    for p in m["packs"]:
        require(p["upstream_commit"] == PIN, "pack source commit mismatch")
        source = {}
        for s in p["sources"]:
            raw = (DATA / s["file"]).read_bytes()
            require(
                hashlib.sha256(raw).hexdigest() == s["sha256"],
                "upstream hash mismatch: " + s["file"],
            )
            if s["file"].endswith(".pat.txt"):
                source["pat"] = raw
            if s["file"].endswith(".hyp.txt"):
                source["hyp"] = raw
        require(
            hashlib.sha256((DATA / p["pack_file"]).read_bytes()).hexdigest()
            == p["pack"]["pack_sha256"],
            "pack hash drift",
        ) if audit else None
        result.append((p, None if audit else compile_pack(p, source)))
    return m, result


def language_tag(tag):
    """A tag as typography reads `language:`: subtags of 1 to 8 ASCII letters or digits joined by
    hyphens, the first letters only."""
    subtags = tag.split("-")
    return all(
        0 < len(s) <= 8 and s.isascii() and s.isalnum() and (i or s.isalpha())
        for i, s in enumerate(subtags)
    )


def lookup(table, tag):
    """RFC 4647 section 3.4 lookup: the row for the tag, else for the tag with its last subtag
    dropped (and a single-letter subtag left before it), and so on."""
    subtags = tag.lower().split("-")
    while subtags:
        found = table.get("-".join(subtags))
        if found:
            return found
        subtags.pop()
        if len(subtags) > 1 and len(subtags[-1]) == 1:
            subtags.pop()
    return None


def language_table(m):
    """The release's language table (docs/TEXT_COMPOSITION.md "Language tags"): every tag the
    lookup knows and the pack it finds, each pack its own tag's. Checks that rows are sorted and
    unique without regard to case, name a pack or none, never contradict a pack's own tag, find
    by lookup exactly the pack they name, and between them offer every pack."""
    packs = {p["language"] for p in m["packs"]}
    rows = m["languages"]
    keys = [row["tag"].lower() for row in rows]
    require(keys == sorted(set(keys)), "language rows unsorted or repeated")
    table = {tag: tag for tag in packs}
    for row, key in zip(rows, keys):
        require(set(row) <= {"tag", "name", "pack", "lines"}, "language row field: " + key)
        require(language_tag(row["tag"]) and row["name"], "language row tag or name: " + key)
        require(row["pack"] is None or row["pack"] in packs, "language row pack: " + key)
        require(row.get("lines", "dictionary") == "dictionary", "language row lines: " + key)
        require(key not in packs or row["pack"] == key, "language row against its pack: " + key)
        if row["pack"]:
            table[key] = row["pack"]
    for row in rows:
        require(lookup(table, row["tag"]) == row["pack"], "language row lookup: " + row["tag"])
    require(packs <= {row["pack"] for row in rows}, "a pack no language row offers")
    return sorted(table.items())


def language_header(table):
    lines = [
        "#ifndef LITRYN_HYPHENATION_LIANG_LANGUAGES_H",
        "#define LITRYN_HYPHENATION_LIANG_LANGUAGES_H",
        "",
        "/* Generated by tools/compile_hyphenation.py from dependencies/hyphenation/manifest.json:",
        " * do not edit. Every tag the release's language lookup knows and the pack it finds, sorted",
        ' * by tag (docs/TEXT_COMPOSITION.md "Language tags"). */',
        "static const struct liang_language",
        "{",
        "    const char *tag, *pack;",
        "} liang_languages[] = {",
    ]
    lines += ['    {"%s", "%s"},' % row for row in table]
    lines += ["};", "#endif", ""]
    return "\n".join(lines).encode()


def release_header():
    lines = [
        "#ifndef LITRYN_RELEASE_HYPHENATION_H",
        "#define LITRYN_RELEASE_HYPHENATION_H",
        '#include "compatibility.h"',
        "",
        "/* Generated by tools/compile_hyphenation.py from dependencies/hyphenation/packs: do not",
        " * edit. Every file of the release's hyphenation data, its patterns and its word lists, in",
        " * the order of their names, each with the SHA-256 it ends with, of all before. Kept with",
        " * the command, which alone compares them: the language table",
        " * (src/hyphenation_liang_languages.h) is compiled into the browser's engine too, which",
        " * would carry the digests unread, and names no word list. */",
        "static const litryn_release_file release_hyphenation[] = {",
    ]
    lines += [
        '    {"%s", "%s"},' % (file.name, file.read_bytes()[-32:].hex())
        for file in sorted((DATA / "packs").iterdir())
    ]
    lines += ["};", "#endif", ""]
    return "\n".join(lines).encode()


def fixture_header(packs):
    cases = json.loads((ROOT / "tests/hyphenation_liang_words.json").read_text())
    lookup = {p["language"]: (p, d) for p, d in packs}
    lines = [
        "/* Generated source-pattern reference expectations. Do not edit. */",
        "static const struct liang_case { const char *language, *word; size_t count, breaks[32]; } liang_cases[] = {",
    ]
    for case in cases:
        p, d = lookup[case["language"]]
        word = case["word"]
        positions = [len(word[:i].encode("utf-8")) for i in reference(p, d, word)]
        require(
            case["break_bytes"] == positions, "source-pattern fixture expectation drift: " + word
        )
        require(len(positions) <= 32, "fixture capacity")
        text = "".join("\\%03o" % c for c in word.encode("utf-8"))
        values = ", ".join(map(str, positions)) or "0"
        lines.append('    {"%s", "%s", %d, {%s}},' % (p["language"], text, len(positions), values))
    lines.append("};")
    lines += [
        "static const struct liang_logical_case {",
        "    const char *language, *text;",
        "    size_t count, emissions[16][3], duplicates, words, symbols, exception_hits;",
        "} liang_logical_cases[] = {",
    ]
    for case in json.loads((ROOT / "tests/hyphenation_liang_logical.json").read_text()):
        p, d = lookup[case["language"]]
        emissions = logical_reference(p, d, case["text"])
        require(emissions == case["emissions"], "logical reference drift: " + case["text"])
        require(len(emissions) <= 16, "logical fixture capacity")
        text = "".join("\\%03o" % c for c in case["text"].encode("utf-8"))
        values = ", ".join("{" + ", ".join(map(str, e)) + "}" for e in emissions) or "{0}"
        lines.append(
            '    {"%s", "%s", %d, {%s}, %d, %d, %d, %d},'
            % (
                case["language"],
                text,
                len(emissions),
                values,
                case["duplicates"],
                case["words"],
                case["symbols"],
                case["exception_hits"],
            )
        )
    lines.append("};")
    return ("\n".join(lines) + "\n").encode()


def dump(value, indent=""):
    """JSON with two-space indentation, each list of numbers or of number pairs on one line."""
    inner = indent + "  "
    flat = isinstance(value, list) and all(
        isinstance(x, int) or (isinstance(x, list) and all(isinstance(y, int) for y in x))
        for x in value
    )
    if flat:
        return json.dumps(value, separators=(",", ":"))
    if isinstance(value, dict) and value:
        items = (
            json.dumps(k, ensure_ascii=False) + ": " + dump(v, inner) for k, v in value.items()
        )
        return "{\n" + ",\n".join(inner + item for item in items) + "\n" + indent + "}"
    if isinstance(value, list) and value:
        return "[\n" + ",\n".join(inner + dump(v, inner) for v in value) + "\n" + indent + "]"
    return json.dumps(value, ensure_ascii=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    parser.add_argument(
        "--audit", action="store_true", help="verify pins/hashes only, without regeneration"
    )
    args = parser.parse_args()
    m, packs = load(audit=args.audit, generate=not args.check and not args.audit)
    languages = language_header(language_table(m))
    languages_path = ROOT / "src/hyphenation_liang_languages.h"
    release_path = ROOT / "cli/release_hyphenation.h"
    if args.check or args.audit:
        require(languages_path.read_bytes() == languages, "language table drift")
        require(release_path.read_bytes() == release_header(), "release file list drift")
    else:
        languages_path.write_bytes(languages)
    if args.audit:
        print(
            "PASS audited source/pack hashes, exact upstream and pack file sets, language table"
            " and release file list"
        )
        return
    for p, d in packs:
        require(p["pack_file"] == "packs/" + p["language"] + ".hyph", "pack file name")
        raw = pack_bytes(p, d)
        stats = dict(
            pattern_count=len(d["patterns"]),
            dropped_patterns=d["dropped"],
            exception_count=len(d["exceptions"]),
            alphabet_size=len(p["alphabet"]),
            case_map_size=len(d["mapping"]),
            trie_nodes=len(d["nodes"]),
            trie_edges=len(d["edges"]),
            max_pattern_depth=d["depth"],
            max_exception_length=max((len(w) for w, _ in d["parsed_exceptions"]), default=0),
            weight_bytes=len(d["weights"]),
            pack_bytes=len(raw),
            pack_sha256=hashlib.sha256(raw).hexdigest(),
        )
        path = DATA / p["pack_file"]
        if args.check or args.audit:
            require(p["pack"] == stats, "pack manifest drift: " + p["language"])
            require(
                hashlib.sha256(path.read_bytes()).hexdigest() == stats["pack_sha256"],
                "pack bytes drift",
            )
            if args.check:
                require(path.read_bytes() == raw, "regeneration differs")
        else:
            path.write_bytes(raw)
            p["pack"] = stats
        print(p["language"], stats)
    fixtures = fixture_header(packs)
    fixture_path = ROOT / "tests/hyphenation_liang_cases.h"
    if args.check:
        require(fixture_path.read_bytes() == fixtures, "compiled fixture drift")
    else:
        fixture_path.write_bytes(fixtures)
    if not args.check and not args.audit:
        release_path.write_bytes(release_header())
        (DATA / "manifest.json").write_text(dump(m) + "\n")


if __name__ == "__main__":
    main()
