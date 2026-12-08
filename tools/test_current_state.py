#!/usr/bin/env python3
"""The current-state check finds development history where it is cited, and nothing else."""

import unittest

import current_state


def kinds(name, source):
    return [line.split(": ", 2)[1] for line in current_state.findings_in(name, source)]


class CurrentStateTests(unittest.TestCase):
    def test_c_comments_are_checked_and_code_is_not(self):
        source = (
            "/* Wraps a frame (LANGUAGE_12 §5; G15d). */\n"
            "int G15d = 0; // gate s164 timed out\n"
            "/* Sizes stay unbounded (ROADMAP D11). */\n"
            "/* Flat options (amendment 12). */\n"
        )
        self.assertEqual(
            kinds("src/example.c", source),
            [
                "a retired iteration document",
                "a task or slice id",
                "a gate name",
                "a ROADMAP item number",
                "an iteration amendment",
            ],
        )

    def test_test_names_are_checked(self):
        self.assertEqual(
            kinds("tests/example.mjs", "test('W2e wraps a spread', run);\n"), ["a task or slice id"]
        )
        # A string in production code is data: a font name, a PDF operator, a wire word.
        self.assertEqual(kinds("src/example.c", 'literal(w, "G15d");\n'), [])

    def test_markdown_prose_is_checked_and_code_is_not(self):
        source = "Built in G1c (LANGUAGE_12 §2).\n\n```\nG1c\n```\n\nThe `G1c` spelling.\n"
        self.assertEqual(
            kinds("docs/EXAMPLE.md", source),
            ["a retired iteration document", "a task or slice id"],
        )

    def test_hash_and_litryn_comments_are_checked(self):
        self.assertEqual(
            kinds("tools/example.py", 'x = "#G6d"  # read (G6d)\n'), ["a task or slice id"]
        )
        self.assertEqual(
            kinds("tests/fixtures/example.litryn", "-- A spread (G19n).\nG19n\n"),
            ["a task or slice id"],
        )

    def test_current_citations_pass(self):
        source = (
            '/* A path frame\'s box (LANGUAGE §5, "Text on a path"; DEVELOPMENT "No artificial\n'
            ' * limits"). Fixed-point Q16 and C17 are not ids; nor is K100 or A4 paper. */\n'
        )
        self.assertEqual(kinds("src/example.c", source), [])
        self.assertEqual(kinds("docs/ROADMAP.md", "### D11 Size\n\nF5 tables are built.\n"), [])

    def test_status_keeps_its_gate_marker_only(self):
        self.assertEqual(kinds("docs/STATUS.md", "| Text on a path | works (gate pending) |\n"), [])
        self.assertEqual(
            kinds("docs/STATUS.md", "| Text on a path | works (G15d) |\n"), ["a task or slice id"]
        )
        self.assertEqual(kinds("docs/OTHER.md", "Works (gate pending).\n"), ["a gate name"])

    def test_cited_sections_exist(self):
        documents = current_state.index(
            {
                "LANGUAGE": "## 8. Writing details\n### \\link, \\ref\nA link is written"
                " where its text stands.\n**Saturated lines.** Text.\n| Row name | value |\n",
                "EDITING": "# Editing\n## Spaces\n",
            }
        )

        def cited(name, source):
            return [
                line.split(": ", 1)[1] for line in current_state.cited_in(name, source, documents)
            ]

        held = (
            '/* A ref (LANGUAGE §8 "\\ref", "\\link"; LANGUAGE "Saturated lines", "Row name";\n'
            ' * EDITING "Spaces"; LANGUAGE "a link is written where its\n * text stands"). */\n'
            'int x = f(LANGUAGE "Gone"); // LANGUAGE §8\n'
        )
        self.assertEqual(cited("src/example.c", held), [])
        lacking = (
            '/* LANGUAGE §9 "Links and\n * references"; EDITING "Gone", "a link is written". */\n'
        )
        self.assertEqual(
            cited("src/example.c", lacking),
            [
                "a chapter LANGUAGE lacks: §9",
                'a section LANGUAGE lacks: "Links and references"',
                'a section EDITING lacks: "Gone"',
                'a section EDITING lacks: "a link is written"',
            ],
        )
        self.assertEqual(
            cited("docs/OTHER.md", 'See LANGUAGE "Gone".\n'), ['a section LANGUAGE lacks: "Gone"']
        )

    def test_contracts_name_only_what_the_tree_holds(self):
        files = {"src/real.c", "src/real.h", "cli/module.c", "apps/editor/src/main.ts"}
        dirs = {"src", "cli", "apps", "apps/editor", "apps/editor/src"}
        text = "LITRYN_REAL litryn_real_call doc.paragraph --real-flag wrap-gap menu.open"
        words = set(text.split()) | {"LITRYN_REAL", "litryn_real_call", "paragraph", "wrap-gap"}

        def stale(name, source):
            found = current_state.stale_in(name, source, files, dirs, words, text, {"3158"})
            return [line.split(": ", 1)[1].split(" the tree")[0] for line in found]

        held = (
            "`src/real.c`, `src/real.c:12`, `cli/module`, `src/`, `LITRYN_REAL`,"
            " `litryn_real_call(x)`, `doc.paragraph{}`, `--real-flag`, `wrap-gap: 2mm`,"
            " `src/*.c`, `LITRYN_RE*`, `litryn_`, problem 3158, (3158), (3158 to 3158); a year"
            " (2026 data)\n"
            "The hook `menu.open`.\n`house.body` is a qualified name.\n"
        )
        self.assertEqual(stale("docs/EXAMPLE.md", held), [])
        lacking = (
            "`src/gone.c` `LITRYN_GONE` `litryn_gone()` `LITRYN_NO_*` `--gone` `doc.gone`"
            " `gone-option: 1`\n"
            "Problem 3999 (3998).\nThe hook `menu.gone`.\n"
        )
        self.assertEqual(
            stale("docs/EXAMPLE.md", lacking),
            [
                "a path",
                "an identifier",
                "an identifier",
                "an identifier",
                "a flag",
                "a Lua function",
                "an option",
                "a test hook",
                "a problem code",
                "a problem code",
            ],
        )
        # A code block shows source, not references; a path is named from the checkout's root.
        self.assertEqual(stale("docs/EXAMPLE.md", "```\nsrc/gone.c LITRYN_GONE\n```\n"), [])
        self.assertEqual(stale("docs/EXAMPLE.md", "`apps/editor/src/main.ts`\n"), [])
        self.assertEqual(stale("docs/EXAMPLE.md", "`src/main.ts`\n"), ["a path"])


if __name__ == "__main__":
    unittest.main()
