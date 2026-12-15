#!/usr/bin/env python3
"""Strict parser, flat-table validation and deterministic resource negative controls."""

import copy
import json
from pathlib import Path
import shutil
import tempfile
import unittest
import compile_hyphenation as c


class CompilerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manifest, cls.packs = c.load()
        cls.pack = {p["language"]: (p, d) for p, d in cls.packs}

    def test_patterns(self):
        a = set(map(ord, "abc"))
        self.assertEqual(c.patterns(b"a1bc3\n", a), [((97, 98, 99), [0, 1, 0, 3])])
        self.assertEqual(len(c.patterns(b"a1b\na1b\n", a)), 1)
        # A pattern over the hyphen-minus is left out, whatever else it holds.
        self.assertEqual(c.patterns(b"a1b\n8-7\n.a-8\n", a), [((97, 98), [0, 1, 0])])
        invalid = [
            b"\xff\n",
            b"\xed\xa0\x80\n",
            b"a\0b\n",
            b"3\n",
            b".\n",
            b"a12b\n",
            b"a1b\na2b\n",
            b"a{b\n",
            b"a b\n",
            b"a\tb\n",
            b"ab\r\n",
            b"ab",
            b"\n",
            b"a.b\n",
            b"A1b\n",
            "a١b\n".encode(),
        ]
        for raw in invalid:
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                c.patterns(raw, a)

    def test_exceptions(self):
        a = {ord(x): ord(x) for x in "abc"} | {ord("A"): ord("a")}
        self.assertEqual(c.exceptions(b"ab-c\n", a), [((97, 98, 99), [2])])
        # Folded as the matcher folds: a capital is its letter.
        self.assertEqual(c.exceptions(b"Ab-c\n", a), [((97, 98, 99), [2])])
        for raw in [
            b"-abc\n",
            b"abc-\n",
            b"ab--c\n",
            b"-\n",
            b"ab-c\na-bc\n",
            b"Ab-c\na-bc\n",
            b"a9b\n",
            b"a b\n",
            b"aB\n",
        ]:
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                c.exceptions(raw, a)

    def test_language_table(self):
        table = dict(c.language_table(self.manifest))
        self.assertEqual(c.lookup(table, "de-CH"), "de-1996")
        self.assertEqual(c.lookup(table, "en-US-x-twain"), "en-us")
        self.assertIsNone(c.lookup(table, "x-de"))
        index = {row["tag"]: i for i, row in enumerate(self.manifest["languages"])}

        def changed(change):
            m = copy.deepcopy(self.manifest)
            change(m["languages"], index)
            return m

        changes = [
            # Unsorted, repeated without regard to case, unknown field, malformed tag or no name.
            (lambda rows, i: rows.reverse(), "unsorted"),
            (lambda rows, i: rows.insert(i["de"] + 1, dict(rows[i["de"]], tag="DE")), "unsorted"),
            (lambda rows, i: rows[i["de"]].__setitem__("script", "Latn"), "field"),
            (lambda rows, i: rows[i["de"]].__setitem__("tag", "de-"), "tag or name"),
            (lambda rows, i: rows[i["de"]].__setitem__("name", ""), "tag or name"),
            (lambda rows, i: rows[i["th"]].__setitem__("lines", "spaces"), "lines"),
            # A pack the release lacks, or a pack's own tag finding another pack.
            (lambda rows, i: rows[i["de"]].__setitem__("pack", "de"), "row pack"),
            (lambda rows, i: rows[i["fr"]].__setitem__("pack", "da"), "against its pack"),
            # A row without patterns that the lookup gives some, and a pack no row offers.
            (lambda rows, i: rows[i["ur"]].__setitem__("tag", "uk-x"), "row lookup"),
            (lambda rows, i: rows.__delitem__(i["fi-x-school"]), "no language row offers"),
        ]
        for change, reason in changes:
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                c.language_table(changed(change))

    def test_capitals_folded(self):
        # A case map folds exactly its letters' capitals, Unicode Lu or Lt.
        for language in ("en-us", "el-monoton", "ru"):
            p, _ = self.pack[language]
            c.capitals_folded(p["alphabet"], p["case_map"])
        p, _ = self.pack["en-us"]
        with self.assertRaisesRegex(ValueError, "not Lu or Lt"):
            c.capitals_folded(p["alphabet"], sorted(p["case_map"] + [[0x2160, 97]]))
        with self.assertRaisesRegex(ValueError, "missing capital"):
            c.capitals_folded(p["alphabet"], [m for m in p["case_map"] if m[0] != 65])

    def test_corrupt_typed_tables(self):
        p, original = self.pack["en-us"]
        changes = [
            lambda d: d["nodes"][0].__setitem__(0, 1 << 32),
            lambda d: d["nodes"][0].__setitem__(1, len(d["edges"]) + 1),
            lambda d: d["nodes"][0].__setitem__(2, len(d["weights"]) + 1),
            lambda d: d["edges"].__setitem__(0, (97, len(d["nodes"]))),
            lambda d: d["edges"].__setitem__(1, d["edges"][0]),
            lambda d: d["edges"].__setitem__(0, (0x110000, 1)),
            lambda d: d["weights"].__setitem__(0, 10),
            lambda d: d["mapping"].__setitem__(0, [0xD800, 97]),
            lambda d: d["mapping"].__setitem__(0, [65, 0]),
            lambda d: d["mapping"].__setitem__(1, d["mapping"][0]),
            lambda d: d["exceptions"][0].__setitem__(1, 1 << 32),
            lambda d: d["exceptions"][0].__setitem__(2, len(d["exception_breaks"]) + 1),
            lambda d: d["exception_breaks"].__setitem__(0, 0),
            lambda d: d.__setitem__("depth", 0),
        ]
        for change in changes:
            d = copy.deepcopy(original)
            change(d)
            with self.assertRaises(ValueError):
                c.validate(d, p["alphabet"])

    def test_determinism_and_reference(self):
        for p, d in self.packs:
            pack = c.pack_bytes(p, d)
            self.assertEqual(pack, c.pack_bytes(p, copy.deepcopy(d)))
            # The format's header and trailer: magic, version 1, then the SHA-256 of the rest.
            self.assertEqual(pack[:9], b"LTRNHYPH\x01")
            self.assertEqual(pack[-32:], c.hashlib.sha256(pack[:-32]).digest())
        p, d = self.pack["en-us"]
        self.assertEqual(c.reference(p, d, "associate"), [2, 4])
        no_exceptions = copy.copy(d)
        no_exceptions["parsed_exceptions"] = []
        # A real exception which suppresses ordinary pattern output.
        self.assertEqual(c.reference(p, d, "project"), [])
        self.assertNotEqual(c.reference(p, no_exceptions, "project"), [])
        # Max-overlay, sentinels and minima on a small source-only oracle.
        tiny = {"case_map": [[97, 97], [98, 98], [99, 99]], "left_min": 1, "right_min": 1}
        parsed = {
            "patterns": c.patterns(b"a1b\n.a2b\nb3c\n", {97, 98, 99}),
            "parsed_exceptions": [],
        }
        self.assertEqual(c.reference(tiny, parsed, "abc"), [2])

    def test_transparent_shy_reference(self):
        for language, words in (("en-us", ["hyphenation", "associate"]), ("da", ["københavn"])):
            p, d = self.pack[language]
            for word in words:
                positions = c.reference(p, d, word)
                for at in range(len(word) + 1):
                    logical = word[:at] + "\u00ad" + word[at:]
                    start = 2 if at == 0 else 0
                    length = len(word.encode("utf-8")) + (2 if 0 < at < len(word) else 0)
                    expected = [
                        [start, length, len(word[:i].encode("utf-8")) + (2 if i >= at else 0)]
                        for i in positions
                    ]
                    with self.subTest(word=word, at=at):
                        self.assertEqual(c.logical_reference(p, d, logical), expected)
        p, d = self.pack["en-us"]
        self.assertEqual(
            c.logical_reference(p, d, "as\u00adso\u00adciate"), [[0, 13, 4], [0, 13, 8]]
        )
        self.assertEqual(
            c.logical_reference(p, d, "\u00adhyphenation\u00ad!"), [[2, 11, 4], [2, 11, 8]]
        )
        self.assertEqual(c.logical_reference(p, d, "hy\u2060phenation"), [[5, 9, 9]])

    def test_audit_drift(self):
        saved = c.DATA
        with tempfile.TemporaryDirectory() as tmp:
            c.DATA = Path(tmp) / "data"
            shutil.copytree(saved, c.DATA)
            try:
                c.load(audit=True)
                m = json.loads((c.DATA / "manifest.json").read_text())
                m["format_version"] = 1
                (c.DATA / "manifest.json").write_text(json.dumps(m))
                with self.assertRaises(ValueError):
                    c.load(audit=True)
                (c.DATA / "manifest.json").write_bytes((saved / "manifest.json").read_bytes())
                extra = c.DATA / "da/upstream/extra.pat.txt"
                extra.write_text("a1b\n")
                with self.assertRaises(ValueError):
                    c.load(audit=True)
                extra.unlink()
                source = c.DATA / "da/upstream/hyph-da.pat.txt"
                source.write_bytes(source.read_bytes() + b"a1b\n")
                with self.assertRaises(ValueError):
                    c.load(audit=True)
                source.write_bytes((saved / "da/upstream/hyph-da.pat.txt").read_bytes())
                pack = c.DATA / "packs/da.hyph"
                pack.write_bytes(pack.read_bytes() + b"\n")
                with self.assertRaises(ValueError):
                    c.load(audit=True)
                pack.write_bytes((saved / "packs/da.hyph").read_bytes())
                # A pack without its licence.
                licence = c.DATA / "da/LICENSE"
                licence.unlink()
                with self.assertRaises(ValueError):
                    c.load(audit=True)
                licence.write_bytes((saved / "da/LICENSE").read_bytes())
                # A pack file the manifest does not list.
                stray = c.DATA / "packs/de.hyph"
                stray.write_bytes(b"")
                with self.assertRaises(ValueError):
                    c.load(audit=True)
            finally:
                c.DATA = saved


if __name__ == "__main__":
    unittest.main()
