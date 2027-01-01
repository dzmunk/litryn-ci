"""The hosted CI's lane selection, shards, journey reruns and summary (tools/ci_lanes.py), and the
workflow's shape (.github/workflows/ci.yml)."""

import argparse
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import ci_lanes

WORKFLOW = ci_lanes.ROOT / ".github/workflows/ci.yml"
ALLOWED = {
    "actions/checkout",
    "actions/cache/restore",
    "actions/cache/save",
    "actions/upload-artifact",
    "actions/download-artifact",
    "actions/setup-node",
}


def jobs(text: str) -> dict[str, str]:
    """Each job's block, by name (the workflow's two-space job keys; not a YAML parser)."""
    body = text.split("\njobs:\n", 1)[1]
    names = re.findall(r"^  ([a-z][a-z0-9-]*):\n", body, re.M)
    blocks = re.split(r"^  [a-z][a-z0-9-]*:\n", body, flags=re.M)[1:]
    return dict(zip(names, blocks, strict=True))


class CiLaneTests(unittest.TestCase):
    def test_sweep_batches_share_their_cost_until_all_are_measured(self):
        names = [f"litryn.edit_sweep.{i + 1}" for i in range(16)]
        self.assertEqual(ci_lanes.ctest_costs(names, {}), dict.fromkeys(names, 1.0))
        known = dict.fromkeys(names[:4], 400.0)
        known["other"] = 8.0
        costs = ci_lanes.ctest_costs([*names, "other"], known)
        self.assertEqual(costs, {**dict.fromkeys(names, 100.0), "other": 8.0})
        shards = ci_lanes.balance(costs, 5)
        self.assertEqual(sorted(len(set(part) & set(names)) for part in shards), [3, 3, 3, 3, 4])
        complete = {name: float(i + 1) for i, name in enumerate(names)}
        self.assertEqual(ci_lanes.ctest_costs(names, complete), complete)

    def test_balance_is_deterministic_and_covers_every_test_once(self):
        cost = {f"t{i}": float(i % 7) for i in range(40)}
        parts = ci_lanes.balance(cost, 5)
        self.assertEqual(parts, ci_lanes.balance(dict(reversed(cost.items())), 5))
        names = [n for p in parts for n in p]
        self.assertEqual(sorted(names), sorted(cost))
        loads = [sum(cost[n] for n in p) for p in parts]
        self.assertLessEqual(max(loads) - min(loads), max(cost.values()))

    def test_cost_data_holds_passed_tests_and_stops_at_the_failed_list(self):
        with tempfile.TemporaryDirectory(prefix="litryn-ci-costs-") as directory:
            path = Path(directory) / "CTestCostData.txt"
            path.write_text("litryn.a 3 2.5\nlitryn.b c 1 7\nlitryn.d 0 0\nbad\n---\nlitryn.d\n")
            self.assertEqual(ci_lanes.read_costs(path), {"litryn.a": 2.5, "litryn.b c": 7.0})
            self.assertEqual(ci_lanes.read_costs(Path(directory) / "missing"), {})

    def scope(self, changed: list[str] | None) -> list[str]:
        def git(*args):
            if args[0] == "rev-parse":
                if changed is None:
                    raise subprocess.CalledProcessError(1, args)
                return "base\n"
            return "".join(n + "\n" for n in changed)

        lines = []
        with (
            patch.object(ci_lanes, "git", git),
            patch.dict("os.environ", {"GITHUB_OUTPUT": ""}),
            patch.object(sys, "stdout") as out,
        ):
            out.write.side_effect = lines.append
            ci_lanes.scope(argparse.Namespace(scope="auto", base=None, lanes=""))
        return json.loads("".join(lines).split("lanes=", 1)[1])

    def test_auto_scope_matches_the_hand_off_rule(self):
        self.assertEqual(self.scope(["docs/STATUS.md", "README.md"]), [])
        self.assertEqual(self.scope(["tests/editor_wire.mjs", "docs/A.md"]), ci_lanes.AUTO_CTEST)
        for name in ("src/a.c", "include/litryn/x.h", "cmake/X.cmake", "wasm/x.js"):
            self.assertEqual(self.scope([name]), ci_lanes.AUTO_FULL, name)
        self.assertEqual(self.scope(None), ci_lanes.LANES)

    def run_journeys(self, outcomes: dict[str, list[int]]) -> dict:
        calls = []

        def once(run, worker, logs, attempt, timeout):
            key = f"{run['name']} {run['browser']}"
            calls.append((key, attempt))
            passed = outcomes[key].pop(0) == 0
            return dict(passed=passed, seconds=1, log=f"{key}{attempt}.log", detail="exit 1")

        runs = [
            dict(name=n.split()[0], browser=n.split()[1], route="native", lane="smoke", seconds=5)
            for n in outcomes
        ]
        with (
            tempfile.TemporaryDirectory(prefix="litryn-ci-journeys-") as directory,
            patch.object(ci_lanes, "journey_runs", return_value=runs),
            patch.object(ci_lanes, "journey_once", once),
            patch.object(sys, "stdout"),
        ):
            args = argparse.Namespace(
                lane=["smoke"], route="native", shards=1, index=1, worker="w",
                logs=directory, jobs=2, timeout=900,
            )  # fmt: skip
            status = ci_lanes.journeys(args)
            record = json.loads((Path(directory) / "journeys.json").read_text())
        record["status"], record["calls"] = status, calls
        return record

    def test_a_failed_journey_reruns_once_and_counts(self):
        record = self.run_journeys(
            {"a google-chrome": [0], "b firefox": [1, 0], "c firefox": [1, 1]}
        )
        outcomes = {f"{r['name']} {r['browser']}": r["outcome"] for r in record["runs"]}
        self.assertEqual(
            outcomes, {"a google-chrome": "PASS", "b firefox": "FLAKE", "c firefox": "FAIL"}
        )
        self.assertEqual(record["status"], 1)
        self.assertEqual(sorted(c for c in record["calls"] if c[1] == "-rerun"),
                         [("b firefox", "-rerun"), ("c firefox", "-rerun")])  # fmt: skip

    def summarize(self, records: list[dict], needs: dict, report_only=()) -> tuple[int, str]:
        with tempfile.TemporaryDirectory(prefix="litryn-ci-summary-") as directory:
            root = Path(directory)
            for i, record in enumerate(records):
                folder = root / f"lane-{i}"
                folder.mkdir()
                inventory = record.pop("inventory", None)
                if inventory:
                    (folder / "inventory.json").write_text(json.dumps(inventory))
                base = dict(outcome="success", started=0, seconds=60, ctest_passed=0)
                (folder / "result.json").write_text(
                    json.dumps({**base, "ctest_failed": 0, **record})
                )
            out = root / "summary.md"
            args = argparse.Namespace(
                results=directory,
                needs=json.dumps(needs),
                out=str(out),
                report_only=list(report_only),
                title="s226: Snapshot of 1234567 A subject\n\nbody",
            )
            with patch.object(sys, "stdout"):
                status = ci_lanes.summary(args)
            return status, out.read_text()

    def test_summary_names_flakes_and_fails_a_lost_shard_test(self):
        needs = {"plan": {"result": "success"}, "esan": {"result": "success"},
                 "journeys": {"result": "success"}, "smoke": {"result": "skipped"}}  # fmt: skip
        shards = [
            dict(lane="esan", shard="1", inventory=dict(tests=3, shard=["a", "b"])),
            dict(lane="esan", shard="2", inventory=dict(tests=3, shard=["c"])),
            dict(lane="journeys", journeys=dict(PASS=3, FLAKE=1, FAIL=0), flakes=["x firefox"]),
        ]
        status, text = self.summarize([dict(s) for s in shards], needs)
        self.assertEqual(status, 0, text)
        self.assertTrue(text.startswith("## s226: Snapshot of 1234567 A subject: lanes passed\n"))
        self.assertIn("FLAKE x firefox", text)
        self.assertIn("| smoke | not selected", text)
        shards[1]["inventory"] = dict(tests=3, shard=["b"])
        status, text = self.summarize([dict(s) for s in shards], needs)
        self.assertEqual(status, 1)
        self.assertIn("not the inventory once", text)

    def test_a_result_counts_ctest_in_both_its_forms(self):
        with tempfile.TemporaryDirectory(prefix="litryn-ci-result-") as directory:
            logs = Path(directory)
            (logs / "a.log").write_text("100% tests passed out of 126\n")
            (logs / "b.log").write_text("98% tests passed, 7 tests failed out of 323\n")
            args = argparse.Namespace(
                lane="arm64", shard="", outcome="failure", started=0.0, logs=directory
            )
            with patch.object(sys, "stdout"):
                ci_lanes.result(args)
            record = json.loads((logs / "result.json").read_text())
        self.assertEqual((record["ctest_passed"], record["ctest_failed"]), (442, 7))

    def test_a_result_names_the_tests_that_ran_to_an_end(self):
        log = (
            "  1/5 Test  #7: litryn.a ......   Passed    0.02 sec\n"
            " 2/5 Test #17: litryn.b-1 ...***Failed    1.50 sec\n"
            "3/5 Test #3: litryn.c .......***Timeout  60.01 sec\n"
            "4/5 Test #4: litryn.d .......***Not Run   0.00 sec\n"
            "5/5 Test #5: litryn.e .......***Skipped   0.01 sec\n"
            "      Start 6: litryn.f\n"
        )
        self.assertEqual(ci_lanes.RAN.findall(log), ["litryn.a", "litryn.b-1", "litryn.c"])

    def test_a_result_lists_what_every_configured_tree_registers(self):
        with tempfile.TemporaryDirectory(prefix="litryn-ci-trees-") as directory:
            root = Path(directory)
            for tree, test in (("one", "litryn.a"), ("two", "litryn.b")):
                (root / tree).mkdir()
                (root / tree / "CMakeCache.txt").touch()
                (root / tree / "CTestTestfile.cmake").write_text(f'add_test({test} "true")\n')
            (root / "reader").mkdir()
            (root / "reader/CMakeCache.txt").touch()
            self.assertEqual(ci_lanes.registered_tests(root), {"litryn.a", "litryn.b"})

    def test_summary_fails_a_test_that_is_registered_and_run_nowhere(self):
        needs = {"plan": {"result": "success"}, "assets": {"result": "success"},
                 "native": {"result": "success"}}  # fmt: skip
        records = [dict(lane="assets", registered=["a", "b", "c"], ran=["c"]),
                   dict(lane="native", registered=["a"], ran=["a"])]  # fmt: skip
        status, text = self.summarize([dict(r) for r in records], needs)
        self.assertEqual(status, 1)
        self.assertIn("no lane runs b |", text)
        left = needs | {"macos": {"result": "skipped"}}
        self.assertEqual(self.summarize([dict(r) for r in records], left)[0], 1)
        records[0]["ran"] = ["b", "c"]
        self.assertEqual(self.summarize([dict(r) for r in records], needs)[0], 0)
        # Some lanes alone are not held to it.
        records[0]["ran"] = []
        needs["native"] = {"result": "skipped"}
        self.assertEqual(self.summarize([dict(records[0])], needs)[0], 0)

    def test_summary_fails_a_failed_or_missing_lane(self):
        needs = {"checks": {"result": "failure"}}
        status, text = self.summarize([], needs)
        self.assertEqual(status, 1)
        self.assertIn("FAILURE (no record)", text)

    def test_a_report_only_lane_is_shown_and_never_fails_the_run(self):
        needs = {"macos": {"result": "failure"}, "checks": {"result": "success"}}
        records = [dict(lane="macos", outcome="failure", failures=["native-build"]),
                   dict(lane="checks")]  # fmt: skip
        status, text = self.summarize(records, needs, report_only=["macos"])
        self.assertEqual(status, 0, text)
        self.assertIn("| macos | FAIL (report only) |", text)
        self.assertIn("FAIL native-build", text)
        status, text = self.summarize(records, needs)
        self.assertEqual(status, 1)

    def test_selected_lanes_replace_the_scope_and_unknown_ones_refuse(self):
        output = io.StringIO()
        with patch.dict(os.environ, {"GITHUB_OUTPUT": ""}), patch.object(sys, "stdout", output):
            self.assertEqual(
                ci_lanes.scope(argparse.Namespace(scope="auto", base=None, lanes="wasm checks")), 0
            )
        self.assertIn('lanes=["checks", "wasm"]', output.getvalue())
        with patch.object(sys, "stderr", io.StringIO()):
            self.assertEqual(
                ci_lanes.scope(argparse.Namespace(scope="full", base=None, lanes="nothing")), 2
            )

    def test_a_selected_lane_brings_the_lanes_its_job_needs(self):
        output = io.StringIO()
        with patch.dict(os.environ, {"GITHUB_OUTPUT": ""}), patch.object(sys, "stdout", output):
            self.assertEqual(
                ci_lanes.scope(
                    argparse.Namespace(scope="full", base=None, lanes="browser-journeys")
                ),
                0,
            )
        self.assertIn('lanes=["assets", "wasm", "browser-journeys"]', output.getvalue())
        # REQUIRES is the workflow's own needs, less plan and the summary's.
        for name, block in jobs(WORKFLOW.read_text()).items():
            if name in ci_lanes.LANES:
                needs = re.search(r"^    needs: \[([^\]]*)\]", block, re.M)
                listed = [n.strip() for n in needs.group(1).split(",")] if needs else []
                self.assertEqual(
                    sorted(n for n in listed if n != "plan"),
                    sorted(ci_lanes.REQUIRES.get(name, [])),
                    name,
                )

    def test_workflow_runs_only_in_the_mirror_with_pinned_actions(self):
        text = WORKFLOW.read_text()
        self.assertIn('branches: ["gate/**", "agent/**"]', text)
        self.assertIn("  workflow_dispatch:\n", text)
        self.assertIn("permissions:\n  contents: read\n", text)
        found = jobs(text)
        self.assertEqual(set(found), {"plan", "summary", *ci_lanes.LANES})
        for name, block in found.items():
            self.assertIn("github.repository == 'dzmunk/litryn-ci'", block, name)
            if name not in ("plan", "summary"):
                self.assertIn(f"needs.plan.outputs.lanes), '{name}')", block, name)
        self.assertEqual(
            re.search(r"^    needs: \[(.*)\]$", found["summary"], re.M)[1].split(", "),
            ["plan", *ci_lanes.LANES],
        )
        prepare = (ci_lanes.ROOT / ".github/actions/prepare/action.yml").read_text()
        for source in (text, prepare):
            for action, ref in re.findall(r"uses: ([\w./-]+)@(\S+)", source):
                self.assertIn(action, ALLOWED)
                self.assertRegex(ref, r"^[0-9a-f]{40}$")
            for forbidden in ("LITRYN_ALLOW_DESKTOP_IME", "LITRYN_EDITOR_HEADLESS", "--os-ime"):
                self.assertNotIn(forbidden, source)
        self.assertIn('-G "Unix Makefiles"', found["editor-makefiles"])
        self.assertIn("CMAKE_GENERATOR=Ninja", prepare)


if __name__ == "__main__":
    unittest.main()
