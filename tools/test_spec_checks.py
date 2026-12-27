#!/usr/bin/env python3
"""Each of LANGUAGE's drift checks passes the current tree and fails the drift it names."""

import re
import unittest

import spec_checks
from spec_checks import ROOT

CATALOGUE = {3018, 3035}
OPENING = "# Language\n\nWhat is not implemented is marked so.\n\n"
LANGUAGE = (ROOT / "docs/LANGUAGE.md").read_text()
MATRIX = (ROOT / "src/value_matrix.c").read_text()


def refusals(code: str) -> list[str]:
    table = f"| Problem | Code | When |\n| --- | --- | --- |\n| An option it lacks | {code} | |\n"
    return spec_checks.refusal_code_errors("L.md", table, CATALOGUE)


def claim(sample: str) -> list[str]:
    return spec_checks.claim_errors(
        "L.md", f"{OPENING}Columns that grow are not implemented.{sample}\n", CATALOGUE
    )


def limits(value: str) -> list[str]:
    text = f"\n### Limits\n\n| Limit | Value |\n| --- | --- |\n| A cell's `span` | {value} |\n\n# Next\n"
    rows = [("cell", "span", "a whole number from 1 to 65535", "no")]
    return spec_checks.limit_errors(text, rows)


class SpecChecks(unittest.TestCase):
    def test_the_tree_passes(self):
        self.assertEqual(spec_checks.errors(), [])

    def test_a_refusal_row_names_a_catalogued_code(self):
        self.assertEqual(refusals("3018"), [])
        self.assertEqual(refusals("3018, 3035"), [])
        self.assertRegex(refusals("—")[0], "names no problem code")
        self.assertRegex(refusals("3999")[0], "problem 3999 is not in the catalogue")

    def test_a_claim_carries_a_catalogued_sample(self):
        self.assertEqual(claim(" <!-- refused 3035: \\paginate(a){x} -->"), [])
        self.assertRegex(claim("")[0], "carries no refused sample")
        self.assertRegex(claim(" <!-- refused 3999: \\paginate(a){x} -->")[0], "3999 is not in")

    def test_a_limit_is_the_matrix_range(self):
        self.assertEqual(limits("1 to 65535"), [])
        self.assertRegex(
            limits("1 to 16")[0], r"gives `span` \(1, 16\), the value matrix's cell row"
        )
        self.assertRegex(limits("1 or more")[0], r"\(1, None\)")

    def test_a_matrix_range_refuses_its_neighbours(self):
        self.assertEqual(spec_checks.matrix_range_errors(MATRIX), [])
        unbounded = MATRIX.replace(
            '"a whole number from 1 to 4294967294"', '"a whole number from 1"'
        )
        self.assertNotEqual(unbounded, MATRIX)
        self.assertRegex(
            " ".join(spec_checks.matrix_range_errors(unbounded)),
            r"columns states \(1, None\) yet refuses 4294967295",
        )
        widened = MATRIX.replace('"(r:256,g:0,b:0)"', '"(r:300,g:0,b:0)"')
        self.assertNotEqual(widened, MATRIX)
        self.assertRegex(
            " ".join(spec_checks.matrix_range_errors(widened)), "color states .* refuses no 256"
        )

    def test_a_form_row_names_what_its_command_takes(self):
        self.assertEqual(spec_checks.form_errors(LANGUAGE), [])
        row = re.search(r"^\| `\\table` \+ .*$", LANGUAGE, re.MULTILINE)[0]
        lacking = LANGUAGE.replace(row, row.replace(", indent-after`", "`", 1))
        self.assertNotEqual(lacking, LANGUAGE)
        self.assertIn(
            "\\table's form row lacks `indent-after`", " ".join(spec_checks.form_errors(lacking))
        )
        # A family stands for its options; the row of a part reads only its own.
        heading = re.search(r"^\| `\\heading` \| subject.*$", LANGUAGE, re.MULTILINE)[0]
        unfamilied = LANGUAGE.replace(heading, heading.replace(", paragraph properties", ""))
        self.assertIn(
            "\\heading's form row lacks `leading`", " ".join(spec_checks.form_errors(unfamilied))
        )
        self.assertEqual(
            spec_checks.form_segments(
                "`\\list` + `\\item`", ["list", "item"], "`kind`; `\\item`: `id`"
            ),
            {"list": "`kind`; ", "item": "  `id`"},
        )


if __name__ == "__main__":
    unittest.main()
