#!/usr/bin/env python3
"""Bounded Git fixtures and workflow-facing selection/result controls; no builds."""

import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import ci_selection as ci

ROOT = Path(__file__).resolve().parents[1]


def documentation_inputs():
    """What the documentation lane reads, copied from this checkout: every tracked file, since
    the current-state check confirms that each path, identifier and flag a contract names is in
    the tree."""
    listed = subprocess.run(["git", "ls-files", "-z"], cwd=ROOT, check=True, capture_output=True)
    files = {}
    for name in listed.stdout.decode().split("\0"):
        source = ROOT / name
        if name and source.is_file() and not source.is_symlink():
            files[name] = source.read_bytes()
    return files


class SelectionTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="litryn-ci-selection-")
        self.addCleanup(temporary.cleanup)
        self.scratch = Path(temporary.name)
        self.repo = self.scratch / "repo"
        self.repo.mkdir()
        self.git("init", "-q", "-b", "main")
        for key, value in [
            ("user.name", "Fixture"),
            ("user.email", "fixture@example.invalid"),
            ("commit.gpgsign", "false"),
            ("core.autocrlf", "false"),
        ]:
            self.git("config", key, value)
        self.count = 0
        self.base = self.commit(
            {
                "README.md": "# Prose\n",
                "AGENTS.md": "# Guidance\n",
                "docs/guide.md": "# Guide\n",
                "src/core.c": "original\n",
                "tools/check_docs.py": (ROOT / "tools/check_docs.py").read_text(),
                ".github/workflows/native-ci.yml": (
                    ROOT / ".github/workflows/native-ci.yml"
                ).read_text(),
            }
        )

    def git(self, *args):
        return (
            subprocess.check_output(["git", *args], cwd=self.repo, stderr=subprocess.PIPE)
            .decode()
            .strip()
        )

    def commit(self, changes):
        for name, content in changes.items():
            file = self.repo / name
            if content is None:
                file.unlink()
            else:
                file.parent.mkdir(parents=True, exist_ok=True)
                if isinstance(content, bytes):
                    file.write_bytes(content)
                else:
                    file.write_text(content)
        self.git("add", "-A")
        self.git("commit", "--allow-empty", "-qm", "fixture")
        return self.git("rev-parse", "HEAD")

    def push(self, before, after):
        return {
            "before": before,
            "after": after,
            "ref": "refs/heads/main",
            "forced": False,
            "created": False,
            "deleted": False,
        }

    def select(self, event, *, name="push", expected=None, ref=None, root=None, raw=None):
        self.count += 1
        output = self.scratch / f"select-{self.count}"
        event_path = self.scratch / f"event-{self.count}.json"
        event_path.write_text(raw if raw is not None else json.dumps(event))
        values = self.scratch / f"outputs-{self.count}"
        env = {
            **os.environ,
            "GITHUB_EVENT_NAME": name,
            "GITHUB_EVENT_PATH": str(event_path),
            "GITHUB_SHA": expected or self.git("rev-parse", "HEAD"),
            "GITHUB_REF": ref or "refs/heads/main",
            "GITHUB_OUTPUT": str(values),
        }
        result = subprocess.run(
            [
                sys.executable,
                "-B",
                str(ROOT / "tools/ci_selection.py"),
                "select",
                "--output",
                str(output),
            ],
            cwd=root or self.repo,
            env=env,
            capture_output=True,
            text=True,
            timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        record = json.loads((output / "selection.json").read_text())
        self.assertEqual(values.read_text(), f"mode={record['mode']}\n")
        return record, output

    def test_allowed_add_modify_delete_and_doc_rename(self):
        for changes in (
            {"README.md": "# New prose\n"},
            {"AGENTS.md": "# Rules\n"},
            {"docs/new-guide.md": "# New\n"},
            {"docs/new-guide.md": None},
        ):
            before = self.git("rev-parse", "HEAD")
            head = self.commit(changes)
            record, _ = self.select(self.push(before, head))
            self.assertEqual(record["mode"], "docs-only", record)
        before = head
        self.git("mv", "docs/guide.md", "docs/renamed.md")
        head = self.commit({})
        record, _ = self.select(self.push(before, head))
        self.assertEqual(record["mode"], "docs-only", record)
        self.assertEqual({c["status"] for c in record["changes"]}, {"A", "D"})

    def test_mixed_and_operational_markdown_always_full(self):
        for name in (
            "src/new.c",
            "include/new.h",
            "apps/editor/src/new.ts",
            "CMakeLists.txt",
            ".github/workflows/new.yml",
            "tools/new.py",
            "tests/new.c",
            "apps/editor/package-lock.json",
            "dependencies/LICENSE.md",
            "resources/pack.md",
            "examples/example.md",
            "docs/nested/fixture.md",
            "docs/recipe.sh",
            "CODEX_TASK.md",
        ):
            with self.subTest(path=name):
                before = self.git("rev-parse", "HEAD")
                head = self.commit({"README.md": name + "\n", name: "data\n"})
                record, _ = self.select(self.push(before, head))
                self.assertEqual(record["mode"], "full", record)
                self.assertIn(name, [c["path"] for c in record["changes"]])

    def test_renames_across_boundary_and_mode_type_changes(self):
        self.git("mv", "src/core.c", "docs/former-code.md")
        head = self.commit({})
        record, _ = self.select(self.push(self.base, head))
        self.assertEqual(record["mode"], "full")
        before = head
        self.git("mv", "AGENTS.md", "tools/former-guide.md")
        head = self.commit({})
        record, _ = self.select(self.push(before, head))
        self.assertEqual(record["mode"], "full")
        self.assertIn("tools/former-guide.md", [c["path"] for c in record["changes"]])
        before = head
        (self.repo / "docs/former-code.md").chmod(0o755)
        head = self.commit({})
        record, _ = self.select(self.push(before, head))
        self.assertEqual(record["mode"], "full")
        before = head
        (self.repo / "docs/guide.md").unlink()
        (self.repo / "docs/guide.md").symlink_to("../README.md")
        head = self.commit({})
        record, _ = self.select(self.push(before, head))
        self.assertEqual(record["mode"], "full")
        self.assertIn("120000", [c["newMode"] for c in record["changes"]])
        before = head
        self.git("update-index", "--add", "--cacheinfo", f"160000,{head},docs/module.md")
        self.git("commit", "-qm", "gitlink")
        (self.repo / "docs/module.md").mkdir()
        head = self.git("rev-parse", "HEAD")
        record, _ = self.select(self.push(before, head))
        self.assertEqual(record["mode"], "full")
        self.assertIn("160000", [c["newMode"] for c in record["changes"]])

    def test_complete_push_and_large_change_not_last_commit_or_page(self):
        self.commit({"src/core.c": "changed\n"})
        head = self.commit({"README.md": "# Latest docs\n"})
        record, _ = self.select(self.push(self.base, head))
        self.assertEqual(record["mode"], "full")
        before = head
        changes = {f"docs/d{i:04}.md": "# Prose\n" for i in range(420)}
        changes["z-last.c"] = "must not disappear after 300 files\n"
        head = self.commit(changes)
        record, _ = self.select(self.push(before, head))
        self.assertEqual(record["mode"], "full")
        self.assertEqual(len(record["changes"]), 421)
        self.assertIn("z-last.c", [c["path"] for c in record["changes"]])

    def test_unusual_names_are_data_and_not_allowlisted(self):
        names = [
            "docs/spaces here.md",
            "docs/new\nline.md",
            "docs/$(touch owned).md",
            'docs/quote".md',
            "docs/colon:thing.md",
            "docs/é.md",
        ]
        head = self.commit(dict.fromkeys(names, "# Data\n"))
        record, output = self.select(self.push(self.base, head))
        self.assertEqual(record["mode"], "full")
        self.assertEqual({c["path"] for c in record["changes"]}, set(names))
        self.assertIn("new\\nline", (output / "selection.json").read_text())
        self.assertFalse((self.repo / "owned").exists())

    def pr(self, *, earlier_code=False, base_code=False, merge_code=False):
        self.git("checkout", "-qb", "feature", self.base)
        if earlier_code:
            self.commit({"src/core.c": "earlier code\n"})
        head = self.commit({"README.md": "# Latest docs\n"})
        self.git("checkout", "-q", "main")
        base = self.commit({"src/base.c" if base_code else "docs/base.md": "base\n"})
        self.git("merge", "--no-ff", "-qm", "merge", "feature")
        if merge_code:
            self.commit({"src/merge-only.c": "integration\n"})
            # Create a merge result with the extra tree change and the expected parents.
            tree = self.git("rev-parse", "HEAD^{tree}")
            merged = self.git("commit-tree", tree, "-p", base, "-p", head, "-m", "merge result")
            self.git("checkout", "-q", merged)
        tested = self.git("rev-parse", "HEAD")
        return {
            "number": 12,
            "pull_request": {
                "base": {"sha": base},
                "head": {"sha": head},
                "merge_commit_sha": tested,
            },
        }, tested

    def test_pr_docs_complete_history_and_actual_merge(self):
        event, tested = self.pr()
        record, _ = self.select(event, name="pull_request", ref="refs/pull/12/merge")
        self.assertEqual(record["mode"], "docs-only", record)
        self.assertEqual(len(record["comparisons"]), 3)
        self.assertEqual(record["mergeBase"], self.base)
        self.git("checkout", "-q", event["pull_request"]["head"]["sha"])
        record, _ = self.select(event, name="pull_request", ref="refs/pull/12/merge")
        self.assertEqual(record["mode"], "full")
        self.assertNotEqual(record["tested"], tested)

    def test_pr_latest_docs_cannot_hide_earlier_code(self):
        event, _ = self.pr(earlier_code=True)
        record, _ = self.select(event, name="pull_request", ref="refs/pull/12/merge")
        self.assertEqual(record["mode"], "full", record)
        self.assertIn("src/core.c", [c["path"] for c in record["changes"] if c["comparison"] == 0])

    def test_merge_result_code_is_not_ignored(self):
        event, _ = self.pr(merge_code=True)
        record, _ = self.select(event, name="pull_request", ref="refs/pull/12/merge")
        self.assertEqual(record["mode"], "full")
        self.assertIn("src/merge-only.c", [c["path"] for c in record["changes"]])

    def test_base_code_in_tested_merge_selects_full(self):
        event, _ = self.pr(base_code=True)
        record, _ = self.select(event, name="pull_request", ref="refs/pull/12/merge")
        self.assertEqual(record["mode"], "full")
        self.assertIn("src/base.c", [c["path"] for c in record["changes"] if c["comparison"] == 2])

    def test_uncertain_event_and_history_fallbacks(self):
        head = self.commit({"README.md": "# Docs\n"})
        good = self.push(self.base, head)
        cases = [
            dict(good, before="0" * 40),
            dict(good, before="f" * 40),
            dict(good, before="HEAD~1; touch owned"),
            dict(good, after=self.base),
            dict(good, forced=True),
            dict(good, created=True),
            dict(good, deleted=True),
            dict(good, forced="false"),
            dict(good, ref="refs/heads/other"),
            {},
            None,
        ]
        for event in cases:
            with self.subTest(event=event):
                record, _ = self.select(event)
                self.assertEqual(record["mode"], "full")
        record, _ = self.select(good, raw="{invalid json")
        self.assertEqual(record["mode"], "full")
        for name in ("workflow_dispatch", "unknown"):
            record, _ = self.select(good, name=name)
            self.assertEqual(record["mode"], "full")
        record, _ = self.select(good, expected=self.base)
        self.assertEqual(record["mode"], "full")
        record, _ = self.select(self.push(head, head))
        self.assertEqual(record["mode"], "full")
        self.git("checkout", "-qb", "divergent", self.base)
        other = self.commit({"docs/other.md": "# Other\n"})
        record, _ = self.select(self.push(head, other))
        self.assertEqual(record["mode"], "full")
        shallow = self.scratch / "shallow"
        subprocess.run(
            ["git", "clone", "-q", "--depth", "1", self.repo.as_uri(), str(shallow)], check=True
        )
        record, _ = self.select(self.push(self.base, other), root=shallow)
        self.assertEqual(record["mode"], "full")
        self.assertIn("shallow", record["reason"])
        (self.repo / "src/uncommitted.c").write_text("preserve\n")
        record, _ = self.select(self.push(self.base, other))
        self.assertEqual(record["mode"], "full")
        self.assertIn("dirty", record["reason"])

    def test_analysis_limits_keep_raw_record_and_select_full(self):
        head = self.commit({"README.md": "# Docs\n", "docs/new.md": "# New\n"})
        for option, value in [("MAX_DIFF_BYTES", 1), ("MAX_CHANGES", 1)]:
            output = self.scratch / option
            output.mkdir()
            with patch.object(ci, option, value):
                record = ci.classify(
                    self.repo, "push", self.push(self.base, head), head, "refs/heads/main", output
                )
            self.assertEqual(record["mode"], "full")
            self.assertIn("limit exceeded", record["reason"])
            self.assertTrue((output / "diff-0.raw").is_file())

    def test_documentation_checks_run_without_build_tools_and_fail_on_errors(self):
        before = self.commit(documentation_inputs())
        head = self.commit({"README.md": "# Valid prose\n"})
        _, output = self.select(self.push(before, head))
        binary = self.scratch / "forbidden"
        binary.mkdir()
        sentinel = self.scratch / "unexpected-tool"
        for tool in (
            "cmake",
            "ctest",
            "gcc",
            "g++",
            "clang",
            "clang++",
            "make",
            "ninja",
            "node",
            "npm",
            "emcc",
            "emcmake",
            "emsdk",
            "google-chrome",
            "firefox",
            "ibus",
            "weston",
        ):
            file = binary / tool
            file.write_text('#!/bin/sh\necho invoked >> "' + str(sentinel) + '"\nexit 99\n')
            file.chmod(0o755)
        env = {**os.environ, "PATH": str(binary) + os.pathsep + os.environ["PATH"]}
        command = [
            sys.executable,
            "-B",
            str(ROOT / "tools/ci_selection.py"),
            "docs",
            "--selection",
            str(output / "selection.json"),
        ]
        result = subprocess.run(command, cwd=self.repo, env=env, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(
            "PASS local links, anchors, public surface, limits and STATUS size", result.stdout
        )
        self.assertIn("PASS: code, tests and contracts cite only current contracts", result.stdout)
        self.assertIn('"--check"', result.stdout)
        self.assertFalse(sentinel.exists())
        # A contract citing development history fails the lane.
        before = head
        cited = "See " + "LANGUAGE" + "_12 for the design.\n"
        head = self.commit({"docs/guide.md": "# Guide\n\n" + cited})
        _, output = self.select(self.push(before, head))
        command[-1] = str(output / "selection.json")
        result = subprocess.run(command, cwd=self.repo, env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("a retired iteration document", result.stdout)
        head = self.commit({"docs/guide.md": "# Guide\n"})
        before = head
        head = self.commit({"README.md": "[broken](absent.md)\n"})
        _, output = self.select(self.push(before, head))
        command[-1] = str(output / "selection.json")
        result = subprocess.run(command, cwd=self.repo, env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing absent.md", result.stdout)
        before = head
        head = self.commit({"README.md": "# trailing  \n"})
        _, output = self.select(self.push(before, head))
        command[-1] = str(output / "selection.json")
        result = subprocess.run(command, cwd=self.repo, env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("trailing whitespace", result.stdout)
        self.assertFalse(sentinel.exists())


class ResultTests(unittest.TestCase):
    def setUp(self):
        self.jobs = ci.workflow_jobs(ROOT / ".github/workflows/native-ci.yml")

    def outcomes(self, mode):
        needs = {
            job: {"result": "success" if mode == "full" else "skipped", "outputs": {}}
            for job in self.jobs - {"ci-result"}
        }
        needs["ci-selection"] = {"result": "success", "outputs": {"mode": mode}}
        return needs

    def test_valid_modes_and_every_required_failure(self):
        for mode in ("docs-only", "full"):
            needs = self.outcomes(mode)
            result = ci.final_result(needs, self.jobs)
            self.assertEqual(result["status"], "passed")
            if mode == "docs-only":
                self.assertIn("NOT RUN", result["reason"])
        for job in self.jobs - {"ci-result"}:
            for status in ("failure", "cancelled", "skipped", None):
                with self.subTest(job=job, status=status):
                    needs = self.outcomes("full")
                    needs[job]["result"] = status
                    self.assertEqual(ci.final_result(needs, self.jobs)["status"], "failed")
            needs = self.outcomes("full")
            del needs[job]
            self.assertEqual(ci.final_result(needs, self.jobs)["status"], "failed")
        for mode in (None, "", "true", "false", "docs", True):
            needs = self.outcomes("full")
            needs["ci-selection"]["outputs"]["mode"] = mode
            self.assertEqual(ci.final_result(needs, self.jobs)["status"], "failed")
        needs = self.outcomes("full")
        del needs["ci-selection"]["outputs"]
        self.assertEqual(ci.final_result(needs, self.jobs)["status"], "failed")
        for status in ("failure", "cancelled", "skipped"):
            needs = self.outcomes("docs-only")
            needs["ci-selection"]["result"] = status
            self.assertEqual(ci.final_result(needs, self.jobs)["status"], "failed")
        needs = self.outcomes("docs-only")
        needs["native"]["result"] = "success"
        self.assertEqual(ci.final_result(needs, self.jobs)["status"], "failed")
        self.assertEqual(
            ci.final_result(self.outcomes("full"), self.jobs | {"new-gate"})["status"], "failed"
        )

    def test_actual_result_cli_and_invalid_inputs(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for index, (needs, code) in enumerate(
                [(self.outcomes("full"), 0), (self.outcomes("docs-only"), 0), ({}, 1), (None, 1)]
            ):
                env = {
                    **os.environ,
                    "LITRYN_CI_NEEDS": json.dumps(needs),
                    "GITHUB_STEP_SUMMARY": str(root / f"summary-{index}"),
                    "GITHUB_SHA": "1" * 40,
                }
                path = root / f"result-{index}.json"
                result = subprocess.run(
                    [
                        sys.executable,
                        "-B",
                        str(ROOT / "tools/ci_selection.py"),
                        "result",
                        "--output",
                        str(path),
                    ],
                    cwd=ROOT,
                    env=env,
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(result.returncode, code, result.stderr)
                self.assertEqual(
                    json.loads(path.read_text())["status"], "passed" if code == 0 else "failed"
                )
            self.assertIn("NOT RUN", (root / "summary-1").read_text())

    def test_workflow_membership_conditions_and_lightweight_boundary(self):
        workflow = (ROOT / ".github/workflows/native-ci.yml").read_text()
        blocks = dict(
            re.findall(
                r"^  ([a-z][a-z-]*):\n(.*?)(?=^  [a-z][a-z-]*:\n|\Z)",
                workflow.split("\njobs:\n")[1],
                re.M | re.S,
            )
        )
        self.assertEqual(set(blocks), self.jobs)
        original = {
            "validation-tools",
            "native",
            "hyphenation-liang",
            "harfbuzz-vendored",
            "sanitizer",
            "editor-smoke",
            "editor-full",
            "portable-wasm",
            "library-configurations",
            "luajit",
        }
        self.assertTrue(original <= self.jobs)
        for job in self.jobs - {"ci-result", "ci-selection"}:
            self.assertIn("    needs: ci-selection\n", blocks[job])
            self.assertEqual(
                re.findall(r"^    if: (.+)$", blocks[job], re.M),
                [
                    "${{ always() && !(needs.ci-selection.result == 'success' && needs.ci-selection.outputs.mode == 'docs-only') }}"
                ],
            )
            self.assertNotIn("continue-on-error", blocks[job])
        final = blocks["ci-result"]
        self.assertIn("    if: ${{ always() }}", final)
        needs = re.search(r"^    needs: \[([^\n]+)\]$", final, re.M)[1].split(", ")
        self.assertEqual(set(needs), self.jobs - {"ci-result"})
        self.assertEqual(len(needs), len(set(needs)))
        self.assertIn("LITRYN_CI_NEEDS: ${{ toJSON(needs) }}", final)
        selection = blocks["ci-selection"]
        self.assertIn("fetch-depth: 0", selection)
        self.assertNotRegex(selection, r"\bref:")
        self.assertIn("mode: ${{ steps.classify.outputs.mode }}", selection)
        self.assertIn("python3 -B tools/ci_selection.py docs", selection)
        self.assertIn("python3 -B tools/test_ci_selection.py", selection)
        for block in (selection, final):
            for forbidden in (
                "setup-node",
                "npm ",
                "emcmake",
                "validate.py",
                "test_validation.py",
                "editor_ci_session",
                "continue-on-error",
                "|| true",
            ):
                self.assertNotIn(forbidden, block)
            self.assertIn("if: always()\n        uses: actions/upload-artifact@v4", block)
        self.assertIn("name: [gcc-debug, gcc-release, clang-release]", blocks["native"])
        self.assertNotRegex(workflow.split("\njobs:\n")[0], r"paths|pull_request_target")
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "workflow.yml"
            path.write_text(workflow + "\n  future-gate:\n    runs-on: ubuntu-latest\n")
            self.assertEqual(
                ci.final_result(self.outcomes("full"), ci.workflow_jobs(path))["status"], "failed"
            )
            path.write_text(workflow + '\n  "quoted-gate":\n    runs-on: ubuntu-latest\n')
            with self.assertRaises(ValueError):
                ci.workflow_jobs(path)


if __name__ == "__main__":
    unittest.main()
