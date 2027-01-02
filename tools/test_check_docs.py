#!/usr/bin/env python3
"""The documents' editor names check passes names the editor shows and fails stale ones."""

import subprocess
import tempfile
import unittest
from pathlib import Path

import check_docs

MENUS = """export const menuBar = [
    {
        label: 'File',
        test: 'menu.file',
        items: ['file.save', '-', 'file.export'],
    },
];
"""
SPECS = """// A comment names Proof, which the editor never shows.
command('file.save', 'Save', run, { menuTest: 'file.save' });
command('file.export', 'Export…', run, { menuTest: 'file.export' });
const fix = { label: `Use \\\\${name}` };
const bar = verb({ label: 'Replace all', test: 'search.replace-all' });
"""
FIXES = """static const fix gone = {.title = "Remove it"}, meant = {.title = "Take \\\\"};
    snprintf(title, sizeof(title), "Number all %ss", name);
"""

APP = """# Editor app

## GUI controls

| Control | DOM | Notes |
| --- | --- | --- |
| File → Save | `file.save` | |
| Find bar | `search.replace-*` | |
"""


def errors(guide, app=APP):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        files = {
            "apps/editor/src/commands/menus.ts": MENUS,
            "apps/editor/src/commands/specs.ts": SPECS,
            "apps/editor/src/commands/specs.test.ts": "assert('Proof');\n",
            "examples/notes.litryn": "-- Proof is a comment\n\\paginate{Starter}\n",
            "protocol/problems.txt": "3001 The value is not a length.\n",
            "app/language_fix.c": FIXES,
            "docs/EDITOR_GUIDE.md": guide,
            "docs/EDITOR_APP.md": app,
        }
        for name, text in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)
        subprocess.run(["git", "init", "-q"], cwd=root, check=True)
        subprocess.run(["git", "add", "."], cwd=root, check=True)
        return [error.split(": ", 1)[1] for error in check_docs.ui_name_errors(root)]


class UiNameTests(unittest.TestCase):
    def test_shown_names_pass(self):
        guide = (
            "Choose **File → Export…**, then **Replace all**. The mark offers **Use \\sqrt**;\n"
            "the starter **Starter** says **The value is not a length**.\n\n"
            "```\n**Proof**\n```\n"
        )
        self.assertEqual(errors(guide), [])
        guide = "**Remove it**, **Number all tables** and **Take \\sqrt** mend it.\n"
        self.assertEqual(errors(guide), [])

    def test_stale_names_fail(self):
        # Comments, tests and a document's comments are not what the editor shows.
        self.assertEqual(errors("Choose **Proof**.\n"), ["the editor shows no **Proof**"])
        self.assertEqual(
            errors("Choose **File → Replace all**.\n"), ["the File menu has no **Replace all**"]
        )

    def test_menu_paths_in_prose_name_menu_items(self):
        self.assertEqual(
            errors("Use File → Export… or File → Print.\n"), ["the File menu has no **Print**"]
        )

    def test_control_hooks_are_the_apps(self):
        app = APP.replace("`file.save`", "`file.saved`").replace("search.replace-*", "find.*")
        self.assertEqual(
            errors("", app),
            ["the app holds no hook `file.saved`", "the app holds no hook `find.*`"],
        )


if __name__ == "__main__":
    unittest.main()
