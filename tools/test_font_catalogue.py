#!/usr/bin/env python3
"""Negative controls for the font catalogue's checks (tools/font_catalogue.py)."""

import contextlib
import copy
import io
import json
import unittest
import unittest.mock
import urllib.error

import font_catalogue as c


class CatalogueTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manifest = json.loads((c.DATA / "catalogue.json").read_text())

    def test_catalogue(self):
        fallback = json.loads((c.DATA / "fallback.json").read_text())
        bundle = c.default_bundle(fallback)
        known = c.known_coverage(c.HEADER.read_text())
        made = c.header(
            c.catalogue(self.manifest),
            c.fallback(fallback, bundle if bundle.is_dir() else None, known),
        )
        self.assertEqual(made, c.HEADER.read_bytes())
        thai = lambda m: next(f for f in m["families"] if f["family"] == "Noto Serif Thai")
        for change, reason in [
            (lambda m: thai(m).update(scripts=["thai"]), "scripts"),
            (lambda m: m["families"].append(copy.deepcopy(thai(m))), "names twice"),
            (lambda m: m.update(bundle="one"), "bundle name"),
            (lambda m: thai(m).update(family="Noto Serif Thaï"), "no coverage|single spaces"),
        ]:
            changed = copy.deepcopy(fallback)
            change(changed)
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                c.fallback(changed, bundle if bundle.is_dir() else None, known)
        if bundle.is_dir():
            # The bundle's bytes are what the pin says, and a collection's regions are its own.
            cjk = lambda m: next(f for f in m["families"] if f["family"] == "Noto Serif CJK")
            for change, reason in [
                (lambda m: thai(m)["faces"][0].update(sha256="0" * 64), "face bytes differ"),
                (lambda m: thai(m).update(version="9"), "version string"),
                (lambda m: cjk(m)["faces"][1].update(language="en"), "one region"),
            ]:
                changed = copy.deepcopy(fallback)
                change(changed)
                with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                    c.fallback(changed, bundle, known)

        def family(name):
            return lambda m: next(f for f in m["families"] if f["family"] == name)

        garamond, plex = family("EB Garamond"), family("IBM Plex Mono")
        controls = [
            (lambda m: m["families"].append(copy.deepcopy(garamond(m))), "names twice"),
            (lambda m: garamond(m).update(kind="script"), "family kind"),
            (lambda m: garamond(m).update(family="EB  Garamond"), "single spaces"),
            (lambda m: garamond(m).update(version="v1"), "version"),
            (lambda m: garamond(m)["faces"][0].update(sha256="0" * 64), "face bytes differ"),
            (lambda m: garamond(m)["faces"][0].update(bytes=1), "face bytes differ"),
            (lambda m: garamond(m)["licenceFile"].update(sha256="0" * 64), "licence bytes"),
            (lambda m: garamond(m)["faces"].pop(), "differ from the catalogue"),
            (lambda m: garamond(m)["faces"][0].update(weight=400), "a variable face its axis"),
            (lambda m: plex(m)["faces"][0].update(weight=500), "OS/2 weight"),
            (lambda m: plex(m)["faces"][1].update(italic=False), "states a face twice"),
            (lambda m: garamond(m).update(kind="maths"), "MATH"),
            (lambda m: garamond(m)["faces"][0].update(style="x"), "face fields"),
        ]
        for change, reason in controls:
            changed = copy.deepcopy(self.manifest)
            change(changed)
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                c.catalogue(changed)


class DownloadTests(unittest.TestCase):
    def download(self, *answers):
        """What `download` gives where the host answers so in turn, and the waits between."""
        turns, waits = iter(answers), []

        def urlopen(url, timeout):
            answer = next(turns)
            if isinstance(answer, tuple):
                raise urllib.error.HTTPError(url, answer[0], "refused", answer[1], None)
            if isinstance(answer, Exception):
                raise answer
            return contextlib.closing(io.BytesIO(answer))

        with (
            unittest.mock.patch.object(c.urllib.request, "urlopen", urlopen),
            unittest.mock.patch.object(c.time, "sleep", waits.append),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            try:
                return c.download("https://host/face"), waits
            except OSError as error:
                return error, waits

    def test_download(self):
        lost = urllib.error.URLError("no route")
        self.assertEqual(self.download(b"face"), (b"face", []))
        # A busy host and a lost connection are asked again, after the time the host names where that
        # is longer: one that says "at once" is as busy then.
        self.assertEqual(self.download((429, {}), b"face"), (b"face", [c.WAITS[0]]))
        self.assertEqual(self.download((429, {"Retry-After": "7"}), b"face"), (b"face", [7]))
        at_once = (503, {"Retry-After": "0"})
        self.assertEqual(self.download(at_once, at_once, b"face"), (b"face", list(c.WAITS[:2])))
        self.assertEqual(self.download((503, {}), lost, b"face"), (b"face", list(c.WAITS[:2])))
        # A file that is not there is not, and a host busy to the last says so.
        gone, waits = self.download((404, {}), b"face")
        self.assertEqual((gone.code, waits), (404, []))
        busy, waits = self.download(*[(429, {})] * (len(c.WAITS) + 1), b"face")
        self.assertEqual((busy.code, waits), (429, list(c.WAITS)))


if __name__ == "__main__":
    unittest.main()
