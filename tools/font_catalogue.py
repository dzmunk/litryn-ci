#!/usr/bin/env python3
"""The release's faces (docs/LANGUAGE.md "Font catalogue" and "Selection"): checks every pinned
file of the catalogue in dependencies/fonts against catalogue.json, and of the release fallback in
the separately pinned font bundle against fallback.json, and writes, or with --check compares, the
table the hosts compile in (app/font_catalogue_faces.h): each face, each family and the characters
each family covers.

    font_catalogue.py [--check] [--bundle DIR]
    font_catalogue.py fetch [--bundle DIR]

`fetch` downloads the bundle's files from where fallback.json says they came from, each checked by
size and digest, into DIR (default: LITRYN_FONT_BUNDLE, else ~/.cache/litryn/font-bundle-BUNDLE). A
host that is busy or out of reach is asked again after a wait.
Without the bundle, --check compares everything but the fallback families' coverage, which it keeps
from the table."""

from __future__ import annotations

import argparse
import hashlib
import http.client
import json
import os
import re
import struct
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "dependencies/fonts"
HEADER = ROOT / "app/font_catalogue_faces.h"
KINDS = {"text": "TEXT", "sans": "SANS", "mono": "MONO", "maths": "MATHS"}
RESTRICTED = 0x0002
# The seconds a download waits before each further try, where the host names no time of its own.
WAITS = (5, 20, 60, 120)
# The languages a collection's regional faces stand for (LANGUAGE "Selection").
REGIONS = {"ja", "ko", "zh-hans", "zh-hant", "zh-hk"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def default_bundle(manifest):
    if os.environ.get("LITRYN_FONT_BUNDLE"):
        return Path(os.environ["LITRYN_FONT_BUNDLE"])
    return Path.home() / ".cache/litryn" / f"font-bundle-{manifest['bundle']}"


def directory_at(data, at):
    """The table directory of the face whose offset table is at `at`: tag to (offset, length)."""
    require(len(data) >= at + 12, "a face file too short for a table directory")
    count = struct.unpack(">H", data[at + 4 : at + 6])[0]
    require(len(data) >= at + 12 + 16 * count, "a face file's table directory is cut short")
    found = {}
    for i in range(count):
        row = data[at + 12 + 16 * i : at + 28 + 16 * i]
        tag, _, offset, length = struct.unpack(">4sIII", row)
        require(offset + length <= len(data), "a face file's table lies past its end")
        found[tag] = (offset, length)
    return found


def faces_of(data):
    """The offset table of each face a file holds: one, or each of a collection's."""
    if data[:4] != b"ttcf":
        return [0]
    (count,) = struct.unpack(">I", data[8:12])
    return list(struct.unpack(f">{count}I", data[12 : 12 + 4 * count]))


def tables(data, index=0):
    """An OpenType face's table directory: tag to (offset, length)."""
    at = faces_of(data)
    require(index < len(at), "a collection index past its last face")
    return directory_at(data, at[index])


def face_facts(data, index=0):
    """The weight, embedding permission (OS/2 fsType), variability and MATH table of a face."""
    found = tables(data, index)
    require(b"OS/2" in found, "a face without an OS/2 table")
    at = found[b"OS/2"][0]
    (weight,) = struct.unpack(">H", data[at + 4 : at + 6])
    (permission,) = struct.unpack(">H", data[at + 8 : at + 10])
    return weight, permission, b"fvar" in found, b"MATH" in found


def names(data, index=0):
    """A face's Windows English names: ID to text."""
    offset, _ = tables(data, index)[b"name"]
    _, count, strings = struct.unpack(">HHH", data[offset : offset + 6])
    found = {}
    for i in range(count):
        row = data[offset + 6 + 12 * i : offset + 18 + 12 * i]
        platform, _, language, name, length, at = struct.unpack(">HHHHHH", row)
        if platform == 3 and language == 0x409:
            start = offset + strings + at
            found[name] = data[start : start + length].decode("utf-16-be")
    return found


def version(data, index=0):
    """A face's version number, from its version string (name ID 5)."""
    match = re.match(r"Version ([0-9][0-9.]*)", names(data, index).get(5, ""))
    require(match is not None, "a face without a version string")
    return match.group(1).rstrip(".")


def cmap(data, index=0):
    """The scalars a face maps to glyphs: its Unicode cmap (format 12, else 4), as a set."""
    offset, _ = tables(data, index)[b"cmap"]
    (count,) = struct.unpack(">H", data[offset + 2 : offset + 4])
    chosen = {}
    for i in range(count):
        platform, encoding, at = struct.unpack(
            ">HHI", data[offset + 4 + 8 * i : offset + 12 + 8 * i]
        )
        (form,) = struct.unpack(">H", data[offset + at : offset + at + 2])
        if (platform, encoding) in {(3, 10), (0, 4), (0, 6)} and form == 12:
            chosen[12] = offset + at
        elif (platform, encoding) in {(3, 1), (0, 3), (0, 4)} and form == 4:
            chosen.setdefault(4, offset + at)
    scalars = set()
    if 12 in chosen:
        at = chosen[12]
        (groups,) = struct.unpack(">I", data[at + 12 : at + 16])
        for g in range(groups):
            low, high, glyph = struct.unpack(">III", data[at + 16 + 12 * g : at + 28 + 12 * g])
            scalars.update(c for c in range(low, high + 1) if glyph + c - low)
        return scalars
    require(4 in chosen, "a face without a Unicode cmap")
    at = chosen[4]
    (pairs,) = struct.unpack(">H", data[at + 6 : at + 8])
    segments = pairs // 2
    ends = struct.unpack(f">{segments}H", data[at + 14 : at + 14 + pairs])
    starts_at = at + 16 + pairs
    starts = struct.unpack(f">{segments}H", data[starts_at : starts_at + pairs])
    deltas = struct.unpack(f">{segments}h", data[starts_at + pairs : starts_at + 2 * pairs])
    offsets_at = starts_at + 2 * pairs
    offsets = struct.unpack(f">{segments}H", data[offsets_at : offsets_at + pairs])
    for s in range(segments):
        for c in range(starts[s], ends[s] + 1):
            if c == 0xFFFF:
                continue
            if offsets[s] == 0:
                glyph = (c + deltas[s]) & 0xFFFF
            else:
                where = offsets_at + 2 * s + offsets[s] + 2 * (c - starts[s])
                (glyph,) = struct.unpack(">H", data[where : where + 2])
                glyph = (glyph + deltas[s]) & 0xFFFF if glyph else 0
            if glyph:
                scalars.add(c)
    return scalars


def ranges(scalars):
    """Sorted scalars as inclusive [first, last] runs."""
    out = []
    for c in sorted(scalars):
        if out and out[-1][1] + 1 == c:
            out[-1][1] = c
        else:
            out.append([c, c])
    return out


def check_family(family, here, files_fields, fallback):
    name = family["family"]
    require(
        re.fullmatch(r"[A-Za-z0-9]+( [A-Za-z0-9]+)*", name) is not None,
        "a family name outside letters, digits and single spaces: " + name,
    )
    require(re.fullmatch(r"[a-z0-9-]+", family["directory"]) is not None, "directory: " + name)
    licence = family["licenceFile"]
    require(set(licence) == {"file", "upstream", "sha256"}, "licence fields: " + name)
    require(
        hashlib.sha256((here / licence["file"]).read_bytes()).hexdigest() == licence["sha256"],
        "licence bytes differ from the catalogue: " + name,
    )
    on_disk = {p.name for p in here.iterdir()}
    listed = {licence["file"]} | {face["file"] for face in family["faces"]}
    require(on_disk == listed, f"files in {family['directory']} differ from the catalogue")
    styles = set()
    covered = set()
    read = {}
    for face in family["faces"]:
        require(
            set(face) <= files_fields | {"weight", "italic"}
            and {"file", "upstream", "bytes", "sha256"} <= set(face),
            "face fields: " + face["file"],
        )
        require(
            face["file"].endswith((".ttf", ".otf", ".ttc"))
            and (face["file"].endswith(".ttc") == ("index" in face)),
            "face file type: " + face["file"],
        )
        if face["file"] not in read:
            data = (here / face["file"]).read_bytes()
            require(
                len(data) == face["bytes"] and hashlib.sha256(data).hexdigest() == face["sha256"],
                "face bytes differ from the catalogue: " + face["file"],
            )
            read[face["file"]] = data
        data = read[face["file"]]
        index = face.get("index", 0)
        weight, permission, variable, math = face_facts(data, index)
        # Every face may be embedded in a PDF: the release never ships a restricted face.
        require(not permission & RESTRICTED, "a face that may not be embedded: " + face["file"])
        require(
            variable == ("weight" not in face),
            "a static face states its weight, a variable face its axis: " + face["file"],
        )
        require(
            variable or face["weight"] == weight,
            "a static face's weight differs from its OS/2 weight: " + face["file"],
        )
        require(
            math == (family.get("kind") == "maths"), "a maths family's faces have MATH: " + name
        )
        if fallback and face is family["faces"][0]:
            # A family's version is its first face's (its upright's) version string.
            require(version(data, index) == family["version"], "version string: " + name)
        style = (face.get("weight"), face.get("italic", False), face.get("language"))
        require(style not in styles, "a family states a face twice: " + name)
        styles.add(style)
        covered |= cmap(data, index)
    regions = [face.get("language") for face in family["faces"]]
    require(
        all(r is None for r in regions)
        or (set(regions) <= REGIONS and len(set(regions)) == len(regions)),
        "a collection's faces each stand for one region: " + name,
    )
    return ranges(covered)


def catalogue(manifest):
    """Checked families, in catalogue order, each with its faces and coverage."""
    require(set(manifest) == {"archives", "families"}, "catalogue fields")
    families = [dict(f) for f in manifest["families"]]
    require(families, "an empty catalogue")
    names_ = [f["family"] for f in families]
    require(len(set(names_)) == len(names_), "a family the catalogue names twice")
    directories = [f["directory"] for f in families]
    require(len(set(directories)) == len(directories), "a directory two families share")
    files = [face["file"] for f in families for face in f["faces"]]
    require(len(set(files)) == len(files), "a face file two faces share")
    for family in families:
        require(
            set(family) - {"coverage"}
            == {"family", "kind", "directory", "version", "licence", "licenceFile", "faces"},
            "family fields: " + family.get("family", "?"),
        )
        name = family["family"]
        require(family["kind"] in KINDS, "family kind: " + name)
        require(re.fullmatch(r"[0-9][0-9.]*", family["version"]) is not None, "version: " + name)
        family["coverage"] = check_family(
            family, DATA / family["directory"], {"file", "upstream", "bytes", "sha256"}, False
        )
    for url, sha256 in manifest["archives"].items():
        require(re.fullmatch(r"[0-9a-f]{64}", sha256) is not None, "archive digest: " + url)
    return families


def fallback(manifest, bundle, known):
    """Checked release fallback families, in fallback order, each with its faces and coverage:
    read from the bundle when it is there, else `known` (the table's) by family."""
    require(set(manifest) == {"bundle", "families"}, "fallback fields")
    require(re.fullmatch(r"[0-9]+", manifest["bundle"]) is not None, "bundle name")
    families = [dict(f) for f in manifest["families"]]
    require(families, "an empty fallback")
    names_ = [f["family"] for f in families]
    require(len(set(names_)) == len(names_), "a family the fallback names twice")
    for family in families:
        require(
            set(family) - {"coverage"}
            == {"family", "scripts", "directory", "version", "licence", "licenceFile", "faces"},
            "family fields: " + family.get("family", "?"),
        )
        name = family["family"]
        require(
            family["scripts"] and all(re.fullmatch(r"[A-Z][a-z]{3}", s) for s in family["scripts"]),
            "scripts: " + name,
        )
        require(re.fullmatch(r"[0-9][0-9.]*", family["version"]) is not None, "version: " + name)
        here = bundle / family["directory"] if bundle else None
        if here and here.is_dir():
            family["coverage"] = check_family(
                family, here, {"file", "upstream", "bytes", "sha256", "index", "language"}, True
            )
        else:
            require(name in known, "no coverage without the bundle: " + name)
            family["coverage"] = known[name]
    return families


def known_coverage(text):
    """Each fallback family's coverage as the table states it."""
    found = {}
    rows = re.findall(
        r'^    \{"([^"]+)", "[^"]*", LITRYN_FONT_CATALOGUE_\w+, \d+, \d+, (\d+), (\d+)\},$',
        text,
        re.MULTILINE,
    )
    spans = [
        [int(a, 16), int(b, 16)] for a, b in re.findall(r"\{0x([0-9a-f]+), 0x([0-9a-f]+)\}", text)
    ]
    for name, first, count in rows:
        found[name] = spans[int(first) : int(first) + int(count)]
    return found


def header(families, fallbacks):
    lines = [
        "#ifndef LITRYN_FONT_CATALOGUE_FACES_H",
        "#define LITRYN_FONT_CATALOGUE_FACES_H",
        "",
        '#include "font_catalogue.h"',
        "",
        "/* Generated by tools/font_catalogue.py from dependencies/fonts/catalogue.json and",
        " * fallback.json: do not edit. Every face of the release's font catalogue, then of its",
        " * fallback, in that order; then each family: its name, version, kind, faces and the",
        ' * characters its faces cover, as runs of scalars (docs/LANGUAGE.md "Font catalogue"). */',
        "static const litryn_font_catalogue_face catalogue_faces[] = {",
    ]
    first = 0
    rows = []
    spans = []
    for family, kind in [(f, KINDS[f["kind"]]) for f in families] + [
        (f, "FALLBACK") for f in fallbacks
    ]:
        for face in family["faces"]:
            italic = "true" if face.get("italic") else "false"
            language = f'"{face["language"]}"' if "language" in face else "NULL"
            lines.append(
                f'    {{"{family["directory"]}/{face["file"]}", {face.get("weight", 0)}, {italic}, '
                f'{face["bytes"]}, "{face["sha256"]}", {face.get("index", 0)}, {language}}},'
            )
        rows.append(
            f'    {{"{family["family"]}", "{family["version"]}", LITRYN_FONT_CATALOGUE_{kind}, '
            f"{first}, {len(family['faces'])}, {len(spans)}, {len(family['coverage'])}}},"
        )
        first += len(family["faces"])
        spans += family["coverage"]
    lines += ["};", "", "static const litryn_font_catalogue_family catalogue_families[] = {"]
    lines += rows + ["};", "", "static const litryn_font_catalogue_span catalogue_spans[] = {"]
    lines += [f"    {{0x{a:x}, 0x{b:x}}}," for a, b in spans]
    lines += ["};", "#endif", ""]
    return "\n".join(lines).encode()


def download(url):
    """The bytes at `url`. A busy host (429 or 5xx) and a lost connection are tried again after each
    of WAITS, or as much later as the host asks; any other answer, and the last try's, is the
    caller's."""
    for wait in (*WAITS, None):
        try:
            with urllib.request.urlopen(url, timeout=120) as response:
                return response.read()
        except (OSError, http.client.HTTPException) as error:
            code = getattr(error, "code", None)
            if wait is None or (code is not None and code != 429 and code < 500):
                raise
            asked = str(error.headers.get("Retry-After", "")) if code is not None else ""
            wait = max(wait, min(int(asked), 300)) if asked.isdigit() else wait
            print(f"{url}: {error}; again in {wait} s", flush=True)
            time.sleep(wait)


def fetch(manifest, bundle):
    """Downloads every bundle file not already there with its pinned bytes."""
    for family in manifest["families"]:
        here = bundle / family["directory"]
        here.mkdir(parents=True, exist_ok=True)
        wanted = [family["licenceFile"]] + family["faces"]
        for item in wanted:
            path = here / item["file"]
            if path.exists() and hashlib.sha256(path.read_bytes()).hexdigest() == item["sha256"]:
                continue
            data = download(item["upstream"])
            require(
                hashlib.sha256(data).hexdigest() == item["sha256"],
                "the upstream bytes differ from the pin: " + item["upstream"],
            )
            part = path.with_name(path.name + ".part")
            part.write_bytes(data)
            part.replace(path)
    print(f"font bundle {manifest['bundle']} complete in {bundle}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", nargs="?", choices=["fetch"])
    parser.add_argument("--check", action="store_true", help="compare, writing nothing")
    parser.add_argument("--bundle", type=Path, help="the font bundle's directory")
    args = parser.parse_args()
    manifest = json.loads((DATA / "fallback.json").read_text())
    bundle = args.bundle or default_bundle(manifest)
    if args.command == "fetch":
        fetch(manifest, bundle)
        return
    known = known_coverage(HEADER.read_text()) if HEADER.exists() else {}
    made = header(
        catalogue(json.loads((DATA / "catalogue.json").read_text())),
        fallback(manifest, bundle if bundle.is_dir() else None, known),
    )
    if args.check:
        require(
            HEADER.read_bytes() == made, "font catalogue table drift: run tools/font_catalogue.py"
        )
        print("PASS font catalogue: pinned faces, licences and the compiled-in table")
    else:
        HEADER.write_bytes(made)


if __name__ == "__main__":
    main()
