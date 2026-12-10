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

    def test_patterns(self):
        a = set(map(ord, "abc"))
        self.assertEqual(c.patterns(b"a1bc3\n", a), [((97, 98, 99), [0, 1, 0, 3])])
        self.assertEqual(len(c.patterns(b"a1b\na1b\n", a)), 1)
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
        a = set(map(ord, "abc"))
        self.assertEqual(c.exceptions(b"ab-c\n", a), [((97, 98, 99), [2])])
        for raw in [b"-abc\n", b"abc-\n", b"ab--c\n", b"-\n", b"ab-c\na-bc\n", b"a9b\n", b"a b\n"]:
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                c.exceptions(raw, a)

    def test_corrupt_typed_tables(self):
        p, original = self.packs[0]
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
            self.assertEqual(c.render(p, d), c.render(p, copy.deepcopy(d)))
        p, d = self.packs[0]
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
        for p, d in self.packs:
            words = ["hyphenation", "associate"] if p["language"] == "en-us" else ["københavn"]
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
        p, d = self.packs[0]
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
                m["format_version"] = 2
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
                generated = c.DATA / "da/generated.inc"
                generated.write_bytes(generated.read_bytes() + b"\n")
                with self.assertRaises(ValueError):
                    c.load(audit=True)
            finally:
                c.DATA = saved


if __name__ == "__main__":
    unittest.main()
