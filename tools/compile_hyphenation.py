#!/usr/bin/env python3
"""Offline compiler for individually audited Liang sources; never called by CMake."""

from __future__ import annotations
import argparse
import hashlib
import json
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
    result = {}
    for row in rows(raw):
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


def exceptions(raw, alphabet):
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
                require(ord(c) in alphabet, "unsupported exception symbol")
                word.append(ord(c))
        require(word and (not breaks or breaks[-1] < len(word)), "empty word or trailing break")
        key = tuple(word)
        require(key not in result or result[key] == breaks, "conflicting duplicate exception")
        result[key] = breaks
    return sorted(result.items())


def compile_pack(p, source):
    alphabet = p["alphabet"]
    require(
        alphabet == sorted(set(alphabet)) and all(scalar(c) for c in alphabet), "invalid alphabet"
    )
    require(all(c > 127 or 97 <= c <= 122 for c in alphabet), "unexpected ASCII alphabet syntax")
    mapping = p["case_map"]
    require(
        mapping == sorted(mapping) and len({a for a, _ in mapping}) == len(mapping),
        "invalid case-map order",
    )
    require(all(scalar(a) and b in alphabet for a, b in mapping), "invalid scalar mapping")
    require(all([c, c] in mapping for c in alphabet), "missing identity mapping")
    require(all([c, c + 32] in mapping for c in range(65, 91)), "missing ASCII case equivalence")
    require(0 < p["left_min"] <= U32 and 0 < p["right_min"] <= U32, "invalid minima")
    pats = patterns(source["pat"], set(alphabet))
    exc = exceptions(source.get("hyp"), set(alphabet))
    require(
        {c for key, _ in pats for c in key if c} == set(alphabet),
        "alphabet differs from audited patterns",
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


def render(p, d):
    name = p["language"].replace("-", "_")
    lines = [
        "/* Generated by tools/compile_hyphenation.py version 1. Do not edit.",
        f" * {p['license']}; retained language notice:",
        *[(" * " + line).rstrip() for line in p["license_text"].splitlines()],
        " */",
    ]

    def array(ctype, suffix, values):
        lines.append(f"static const {ctype} {name}_{suffix}[] = {{")
        if not values:
            lines.append("    {0}," if ctype.startswith("liang_") else "    0,")
        for v in values:
            lines.append(
                "    "
                + ("{" + ", ".join(map(str, v)) + "}" if isinstance(v, (list, tuple)) else str(v))
                + ","
            )
        lines.append("};")

    for ctype, field in [
        ("liang_node", "nodes"),
        ("liang_edge", "edges"),
        ("unsigned char", "weights"),
        ("liang_exception", "exceptions"),
        ("litryn_u32", "exception_words"),
        ("litryn_u32", "exception_breaks"),
        ("liang_mapping", "mapping"),
    ]:
        array(ctype, field, d[field])
    lines += [
        f"static const liang_pack {name}_pack = {{",
        f'    .language = "{p["language"]}",',
        f"    .left_min = {p['left_min']}, .right_min = {p['right_min']}, .depth = {d['depth']},",
    ]
    for field in (
        "nodes",
        "edges",
        "weights",
        "exceptions",
        "exception_words",
        "exception_breaks",
        "mapping",
    ):
        lines.append(f"    .{field} = {name}_{field}, .{field}_count = {len(d[field])},")
    lines.append("};")
    return ("\n".join(lines) + "\n").encode()


def load(audit=False):
    m = json.loads((DATA / "manifest.json").read_text())
    require(
        (m["format_version"], m["generator_version"], m["commit"], m["snapshot"])
        == (1, 1, PIN, "CTAN-2026.02.21"),
        "unreviewed format/generator/upstream pin",
    )
    require([p["language"] for p in m["packs"]] == ["en-us", "da"], "unreviewed built-in pack set")
    expected = {s["file"] for p in m["packs"] for s in p["sources"]}
    actual = {str(f.relative_to(DATA)) for f in DATA.glob("*/upstream/**/*") if f.is_file()}
    require(actual == expected, "retained upstream file set differs")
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
        require(p["aliases"] == [p["language"]], "unreviewed language aliases")
        require(
            hashlib.sha256((DATA / p["generated_file"]).read_bytes()).hexdigest()
            == p["generated"]["generated_sha256"],
            "generated hash drift",
        ) if audit else None
        result.append((p, None if audit else compile_pack(p, source)))
    return m, result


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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    parser.add_argument(
        "--audit", action="store_true", help="verify pins/hashes only, without regeneration"
    )
    args = parser.parse_args()
    m, packs = load(audit=args.audit)
    if args.audit:
        print("PASS audited source/generated hashes and exact upstream file set")
        return
    for p, d in packs:
        raw = render(p, d)
        stats = dict(
            pattern_count=len(d["patterns"]),
            exception_count=len(d["exceptions"]),
            alphabet_size=len(p["alphabet"]),
            case_map_size=len(d["mapping"]),
            trie_nodes=len(d["nodes"]),
            trie_edges=len(d["edges"]),
            max_pattern_depth=d["depth"],
            max_exception_length=max((len(w) for w, _ in d["parsed_exceptions"]), default=0),
            weight_bytes=len(d["weights"]),
            generated_sha256=hashlib.sha256(raw).hexdigest(),
        )
        path = DATA / p["generated_file"]
        if args.check or args.audit:
            require(p["generated"] == stats, "generated manifest drift: " + p["language"])
            require(
                hashlib.sha256(path.read_bytes()).hexdigest() == stats["generated_sha256"],
                "generated bytes drift",
            )
            if args.check:
                require(path.read_bytes() == raw, "regeneration differs")
        else:
            path.write_bytes(raw)
            p["generated"] = stats
        print(p["language"], stats)
    fixtures = fixture_header(packs)
    fixture_path = ROOT / "tests/hyphenation_liang_cases.h"
    if args.check:
        require(fixture_path.read_bytes() == fixtures, "compiled fixture drift")
    else:
        fixture_path.write_bytes(fixtures)
    if not args.check and not args.audit:
        (DATA / "manifest.json").write_text(json.dumps(m, indent=2) + "\n")


if __name__ == "__main__":
    main()
