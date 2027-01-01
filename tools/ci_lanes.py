#!/usr/bin/env python3
"""The hosted CI's lanes (.github/workflows/ci.yml, docs/VALIDATION.md "CI mirror").

ci_lanes.py scope [--lanes "LANE ..."] [--scope full|auto] [--base REV]
    the lanes a run takes: those --lanes names, with the lanes they need (journeys and
    windows: assets; browser-journeys: assets and wasm); else every lane for `full`; for `auto`,
    what the change from BASE (default HEAD^) to HEAD can affect: nothing for documents
    alone, the editor ctest when no C, header or build file changed, else the editor
    ctest, the Clang build, the product build and both sanitizer lanes. Prints
    `lanes=[...]` (a JSON list) for GITHUB_OUTPUT.
ci_lanes.py ctest --build DIR --shards N --index I --costs FILE --log FILE
        [--select ARG]... [--run ARG]...
    one shard of a configured tree's CTest selection (`ctest --show-only` with the --select
    arguments), balanced by CTest's cost data (FILE, CTestCostData.txt lines; a test it
    does not hold costs the median, a repartitioned edit sweep shares its total), longest
    first, each to the least loaded shard. Runs
    it with the --run arguments and writes the shard's names beside the log.
ci_lanes.py journeys --lane LANE... [--route R] --shards N --index I --worker W
        --logs DIR [--jobs J] [--timeout S]
    one shard of the journey list's runs (tests/journeys.json through tests/journeys.mjs),
    balanced by each run's seconds; JOBS at a time, each with its own TMPDIR. A run that
    fails runs once more: a pass then is a FLAKE, a second failure fails the shard. Writes
    journeys.json (every run's outcome) in DIR.
ci_lanes.py result --lane NAME --outcome O --started EPOCH --logs DIR
    the job's record for the summary (DIR/result.json): outcome, wall time, the test counts
    and the CTests its logs report, and the CTests its configured trees (below $B) register.
ci_lanes.py costs --out FILE FILE...
    merges CTest cost data, a later file's figure for a test replacing an earlier one's.
ci_lanes.py summary --results DIR --needs JSON --out FILE
    the run's per-lane table (markdown) from every job's record and the needs context;
    each journey FLAKE named; exits 1 when a lane failed, a sharded lane lost a test, or,
    with every lane run (macOS aside), a CTest some lane's tree registers ran in none.
"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent

LANES = [
    "checks",
    "dead",
    "native",
    "portability",
    "arm64",
    "macos",
    "windows",
    "sanitizer",
    "editor-gcc",
    "editor-clang",
    "product",
    "editor-makefiles",
    "editor-sanitizer",
    "providers",
    "assets",
    "wasm",
    "smoke",
    "journeys",
    "browser-journeys",
]
# A selected lane brings the lanes its job needs (ci.yml `needs:`), so a selection never skips it.
REQUIRES = {"journeys": ["assets"], "browser-journeys": ["assets", "wasm"], "windows": ["assets"]}
AUTO_CTEST = ["editor-gcc"]
AUTO_FULL = ["editor-gcc", "editor-clang", "product", "sanitizer", "editor-sanitizer"]
DOCUMENT = re.compile(r"^docs/|\.md$")
BUILD_INPUT = re.compile(
    r"\.(c|h|cmake|in)$|(^|/)CMakeLists\.txt$|^(src|cli|include|dependencies|wasm|cmake)/"
)


def git(*args: str) -> str:
    return subprocess.run(
        ["git", *args], cwd=ROOT, check=True, text=True, stdout=subprocess.PIPE
    ).stdout


def scope(args: argparse.Namespace) -> int:
    lanes, reason = LANES, "full matrix"
    chosen = args.lanes.split()
    unknown = [lane for lane in chosen if lane not in LANES]
    if unknown:
        print(f"unknown lanes: {' '.join(unknown)} (lanes: {' '.join(LANES)})", file=sys.stderr)
        return 2
    if chosen:
        chosen += [need for lane in chosen for need in REQUIRES.get(lane, [])]
        lanes, reason = [lane for lane in LANES if lane in chosen], "selected"
    elif args.scope == "auto":
        base = args.base or "HEAD^"
        try:
            git("rev-parse", "--verify", "--quiet", base + "^{commit}")
        except subprocess.CalledProcessError:
            print(f"no base {base}: the full matrix")
        else:
            changed = [n for n in git("diff", "--name-only", base, "HEAD").splitlines() if n]
            if not [n for n in changed if not DOCUMENT.search(n)]:
                lanes, reason = [], "documents only"
            elif any(BUILD_INPUT.search(n) for n in changed):
                lanes, reason = AUTO_FULL, "C, header or build files changed"
            else:
                lanes, reason = AUTO_CTEST, "no C, header or build file changed"
            print(f"{len(changed)} files changed since {base}: {reason}")
    print(f"lanes: {' '.join(lanes) or 'none'} ({reason})")
    line = f"lanes={json.dumps(lanes)}\n"
    if os.environ.get("GITHUB_OUTPUT"):
        with open(os.environ["GITHUB_OUTPUT"], "a") as output:
            output.write(line)
    else:
        sys.stdout.write(line)
    return 0


def read_costs(path: Path) -> dict[str, float]:
    """The seconds of each test that has passed: CTest writes 0 for one that never did."""
    costs = {}
    if path.is_file():
        for line in path.read_text().splitlines():
            if line == "---":
                break
            fields = line.rsplit(" ", 2)
            if len(fields) == 3:
                try:
                    cost = float(fields[2])
                except ValueError:
                    continue
                if cost > 0:
                    costs[fields[0]] = cost
    return costs


def ctest_costs(names: list[str], known: dict[str, float]) -> dict[str, float]:
    """The edit sweep always visits the entire example set. If the set of batches
    changes, estimate each from the measured total until each has its own cost."""
    fallback = statistics.median(known.values()) if known else 1.0
    costs = {name: known.get(name, fallback) for name in names}
    batches = [name for name in names if name.startswith("litryn.edit_sweep.")]
    measured = [known[name] for name in batches if name in known]
    if 0 < len(measured) < len(batches) and sum(measured) > 0:
        share = sum(measured) / len(batches)
        for name in batches:
            costs[name] = share
    return costs


def balance(cost: dict[str, float], shards: int) -> list[list[str]]:
    """Longest first, each to the shard with the least cost so far (ties: the lower index);
    equal costs in name order, so every shard computes the same partition."""
    load, parts = [0.0] * shards, [[] for _ in range(shards)]
    for name in sorted(cost, key=lambda n: (-cost[n], n)):
        index = min(range(shards), key=lambda i: (load[i], i))
        load[index] += cost[name]
        parts[index].append(name)
    return parts


def release_only_excluded() -> list[str]:
    """CTest's arguments leaving out the release_only tests where the run is not the full matrix
    (the workflow's LITRYN_CI_EXCLUDE, set on an agent's push)."""
    label = os.environ.get("LITRYN_CI_EXCLUDE", "")
    return ["-LE", label] if label else []


def ctest(args: argparse.Namespace) -> int:
    listing = subprocess.run(
        [
            "ctest",
            "--test-dir",
            str(args.build),
            "--show-only=json-v1",
            *args.select,
            *release_only_excluded(),
        ],
        check=True,
        text=True,
        stdout=subprocess.PIPE,
    )
    names = [t["name"] for t in json.loads(listing.stdout)["tests"]]
    if not names:
        print("FAILED: an empty CTest selection")
        return 1
    known = read_costs(args.costs)
    estimates = ctest_costs(names, known)
    parts = balance(estimates, args.shards)
    mine = parts[args.index - 1]
    log = Path(args.log)
    log.parent.mkdir(parents=True, exist_ok=True)
    listed = log.with_suffix(".tests")
    listed.write_text("".join(n + "\n" for n in mine))
    (log.parent / "inventory.json").write_text(
        json.dumps({"tests": len(names), "shard": sorted(mine), "index": args.index}) + "\n"
    )
    print(
        f"shard {args.index}/{args.shards}: {len(mine)} of {len(names)} tests, "
        f"{sum(estimates[n] for n in mine):.0f} s estimated cost "
        f"({len([n for n in names if n in known])} tests measured)"
    )
    if not mine:
        return 0
    command = ["ctest", "--test-dir", str(args.build), "--tests-from-file", str(listed), *args.run]
    print("+", " ".join(command), flush=True)
    with log.open("w") as out:
        status = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT).returncode
    text = log.read_text(errors="replace")
    for line in text.splitlines():
        if "tests passed" in line or "***" in line or line.startswith("\t"):
            print(line)
    return status


def journey_runs(lanes: list[str], route: str | None, worker: str) -> list[dict]:
    command = ["node", "tests/journeys.mjs", "runs"]
    for lane in lanes:
        command += ["--lane", lane]
    if route:
        command += ["--route", route]
    listed = subprocess.run(command, cwd=ROOT, check=True, text=True, stdout=subprocess.PIPE)
    runs = []
    for line in listed.stdout.splitlines():
        name, browser, run_route, lane, seconds = line.split()
        runs.append(
            dict(name=name, browser=browser, route=run_route, lane=lane, seconds=int(seconds))
        )
    return runs


def journey_once(run: dict, worker: str, logs: Path, attempt: str, timeout: int) -> dict:
    stem = f"{run['name']}-{run['browser'].removeprefix('google-')}"
    stem += "-wasm" if run["route"] == "wasm" else ""
    log = logs / f"{stem}{attempt}.log"
    output = logs / f"{stem}{attempt}.out"
    argv = subprocess.run(
        [
            "node",
            "tests/journeys.mjs",
            "argv",
            run["name"],
            run["browser"],
            run["route"],
            "--worker",
            worker,
            "--output-dir",
            str(output),
        ],
        cwd=ROOT,
        check=True,
        text=True,
        stdout=subprocess.PIPE,
    ).stdout.splitlines()
    if any(str(output) in a for a in argv):
        output.mkdir(parents=True, exist_ok=True)
    # Its own TMPDIR, short (a browser's socket path must fit 107 bytes): a `litryn-*`
    # directory, `com.google.Chrome.*` or `tmp-*.xpi` the run leaves there fails it.
    temporary = Path(tempfile.mkdtemp(prefix="j", dir=tempfile.gettempdir()))
    started = time.monotonic()
    with log.open("w") as out:
        try:
            status = subprocess.run(
                ["node", f"tests/{run['name']}.mjs", *argv],
                cwd=ROOT,
                env={**os.environ, "TMPDIR": str(temporary)},
                stdout=out,
                stderr=subprocess.STDOUT,
                timeout=timeout,
            ).returncode
        except subprocess.TimeoutExpired:
            status = "timeout"
    seconds = round(time.monotonic() - started)
    leaked = sorted(
        p.name
        for p in temporary.iterdir()
        if p.name.startswith(("litryn-", "com.google.Chrome."))
        or (p.name.startswith("tmp-") and p.name.endswith(".xpi"))
    )
    shutil.rmtree(temporary, ignore_errors=True)
    passed = status == 0 and not leaked
    detail = "" if passed else f"exit {status}" + (f", leaked {' '.join(leaked)}" if leaked else "")
    return dict(passed=passed, seconds=seconds, log=log.name, detail=detail)


def journeys(args: argparse.Namespace) -> int:
    runs = journey_runs(args.lane, args.route, args.worker)
    if not runs:
        print("FAILED: the journey list holds no run for this lane")
        return 1
    keys = {f"{r['name']} {r['browser']} {r['route']}": r for r in runs}
    parts = balance({k: r["seconds"] for k, r in keys.items()}, args.shards)
    mine = [keys[k] for k in parts[args.index - 1]]
    logs = Path(args.logs)
    logs.mkdir(parents=True, exist_ok=True)
    print(
        f"shard {args.index}/{args.shards}: {len(mine)} of {len(runs)} runs, "
        f"{sum(r['seconds'] for r in mine)} s listed",
        flush=True,
    )

    def finish(run: dict) -> dict:
        first = journey_once(run, args.worker, logs, "", args.timeout)
        record = dict(run, outcome="PASS", seconds=first["seconds"], log=first["log"])
        if not first["passed"]:
            print(f"RERUN {run['name']} {run['browser']} {run['route']} ({first['detail']})")
            again = journey_once(run, args.worker, logs, "-rerun", args.timeout)
            record.update(first_failure=first["detail"], rerun_log=again["log"])
            record["outcome"] = "FLAKE" if again["passed"] else "FAIL"
            if not again["passed"]:
                record["detail"] = again["detail"]
        line = f"{record['outcome']} {run['name']} {run['browser']} {run['route']}"
        print(f"{line} ({record['seconds']}s) {record['log']}", flush=True)
        return record

    # JOBS runs at a time, longest first; a failed run reruns at once, in its own slot.
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = list(pool.map(finish, mine))
    record = dict(
        lanes=args.lane,
        route=args.route,
        shard=args.index,
        shards=args.shards,
        listed=len(runs),
        runs=results,
    )
    (logs / "journeys.json").write_text(json.dumps(record, indent=1) + "\n")
    counts = {o: sum(r["outcome"] == o for r in results) for o in ("PASS", "FLAKE", "FAIL")}
    print(f"{counts['PASS']} passed, {counts['FLAKE']} flaky, {counts['FAIL']} failed")
    return 1 if counts["FAIL"] else 0


# CTest's count, which leaves out the failed tests when there are none.
COUNT = re.compile(r"(\d+)% tests passed(?:, (\d+) tests? failed)? out of (\d+)")
# A test CTest ran to an end: one it could not start (`***Not Run`) or that skipped itself did not.
RAN = re.compile(r"Test +#\d+: (\S+) [.]*(?: +Passed|\*\*\*(?!Not Run|Skipped))")


def registered_tests(root: Path, whole: bool = True) -> set[str]:
    """Every CTest the configured trees below `root` register, run there or not; a tree that
    cannot be read is an error, unless the lane failed (not `whole`) and may have left it half
    configured."""
    names = set()
    for tree in sorted(p.parent for p in root.glob("*/CMakeCache.txt")):
        if not (tree / "CTestTestfile.cmake").is_file():
            continue
        listing = subprocess.run(
            ["ctest", "--test-dir", str(tree), "--show-only=json-v1"],
            check=whole,
            text=True,
            stdout=subprocess.PIPE,
        )
        if listing.returncode:
            continue
        names |= {t["name"] for t in json.loads(listing.stdout)["tests"]}
    return names


def result(args: argparse.Namespace) -> int:
    logs = Path(args.logs)
    logs.mkdir(parents=True, exist_ok=True)
    passed = failed = 0
    ran = set()
    for log in sorted(logs.rglob("*.log")):
        text = log.read_text(errors="replace")
        ran |= set(RAN.findall(text))
        for match in COUNT.finditer(text):
            total, bad = int(match[3]), int(match[2] or 0)
            passed, failed = passed + total - bad, failed + bad
    trees = os.environ.get("B")
    registered = registered_tests(Path(trees), args.outcome == "success") if trees else set()
    record = dict(
        lane=args.lane,
        shard=args.shard,
        outcome=args.outcome,
        started=args.started,
        seconds=round(time.time() - args.started),
        ctest_passed=passed,
        ctest_failed=failed,
        ran=sorted(ran),
        registered=sorted(registered),
    )
    journeys_file = logs / "journeys.json"
    if journeys_file.is_file():
        runs = json.loads(journeys_file.read_text())["runs"]
        record["journeys"] = {o: sum(r["outcome"] == o for r in runs) for o in ("PASS", "FLAKE")}
        record["journeys"]["FAIL"] = sum(r["outcome"] == "FAIL" for r in runs)
        record["flakes"] = [
            f"{r['name']} {r['browser']} {r['route']}" for r in runs if r["outcome"] == "FLAKE"
        ]
        record["failures"] = [
            f"{r['name']} {r['browser']} {r['route']}" for r in runs if r["outcome"] == "FAIL"
        ]
    phases = logs / "phases.txt"
    if phases.is_file():
        record["failures"] = [
            line.split(":")[0]
            for line in phases.read_text().splitlines()
            if line.endswith(": FAIL")
        ]
    (logs / "result.json").write_text(json.dumps(record, indent=1) + "\n")
    shown = {k: len(v) if k in ("ran", "registered") else v for k, v in record.items()}
    print(json.dumps(shown))
    return 0


def costs(args: argparse.Namespace) -> int:
    merged: dict[str, float] = {}
    for path in args.files:
        merged.update(read_costs(Path(path)))
    Path(args.out).write_text(
        "".join(f"{name} 1 {cost:.4f}\n" for name, cost in sorted(merged.items())) + "---\n"
    )
    print(f"{len(merged)} tests' costs")
    return 0


def summary(args: argparse.Namespace) -> int:
    needs = json.loads(args.needs)
    title = (args.title.strip().splitlines() or [""])[0]
    lanes: dict[str, list[dict]] = {}
    for path in sorted(Path(args.results).rglob("result.json")):
        record = json.loads(path.read_text())
        inventory = path.parent / "inventory.json"
        if inventory.is_file():
            record["inventory"] = json.loads(inventory.read_text())
        lanes.setdefault(record["lane"], []).append(record)
    failed = False
    rows = ["| Lane | Result | Wall time | Tests | Notes |", "| --- | --- | --- | --- | --- |"]
    for job, need in needs.items():
        if job == "plan":
            continue
        labels = [lane for lane in lanes if lane.split(" ")[0] == job]
        if need.get("result") == "skipped" and not labels:
            rows.append(f"| {job} | not selected | | | |")
            continue
        report = job in args.report_only
        if need.get("result") != "success" and not report:
            failed = True
        if not labels:
            rows.append(f"| {job} | {need.get('result', '?').upper()} (no record) | | | |")
        for label in labels:
            records = lanes[label]
            ok = all(r["outcome"] == "success" for r in records)
            notes = (
                [
                    f"{r['outcome']} shard {r.get('shard', '')}"
                    for r in records
                    if r["outcome"] != "success"
                ]
                if len(records) > 1
                else []
            )
            if len(records) > 1:
                notes.append(
                    "shards "
                    + ", ".join(
                        f"{r.get('shard', '?')}: {r['seconds'] // 60}:{r['seconds'] % 60:02d}"
                        for r in sorted(records, key=lambda r: int(r.get("shard") or 0))
                    )
                )
            for r in records:
                notes += [f"FLAKE {f}" for f in r.get("flakes", [])]
                notes += [f"FAIL {f}" for f in r.get("failures", [])]
            tests = []
            passed = sum(r["ctest_passed"] for r in records)
            bad = sum(r["ctest_failed"] for r in records)
            if passed or bad:
                tests.append(f"ctest {passed} passed, {bad} failed")
            runs = [r["journeys"] for r in records if "journeys" in r]
            if runs:
                tests.append(
                    f"journeys {sum(r['PASS'] for r in runs)} passed, "
                    f"{sum(r['FLAKE'] for r in runs)} flaky, {sum(r['FAIL'] for r in runs)} failed"
                )
            parts = [r["inventory"] for r in records if "inventory" in r]
            if parts:
                names = [n for p in parts for n in p["shard"]]
                totals = {p["tests"] for p in parts}
                if (
                    len(parts) != len(records)
                    or len(totals) != 1
                    or sorted(names) != sorted(set(names))
                    or len(names) != totals.pop()
                ):
                    ok = False
                    notes.append(f"the shards ran {len(names)} tests, not the inventory once")
            failed = failed or (not ok and not report)
            seconds = max(r["seconds"] for r in records)
            shards = f" ({len(records)} shards)" if len(records) > 1 else ""
            rows.append(
                f"| {label}{shards} | {'pass' if ok else 'FAIL'}{' (report only)' if report else ''} | "
                f"{seconds // 60} min "
                f"{seconds % 60:02d} s | {'; '.join(tests)} | {'; '.join(notes)} |"
            )
    # A test only some configuration registers is easily run by none: every lane's tree is held
    # to every lane's run. A run of some lanes says nothing about the others; macOS, which an
    # agent's full matrix leaves out, runs nothing the others do not.
    records = [r for found in lanes.values() for r in found]
    if all(n.get("result") != "skipped" for job, n in needs.items() if job != "macos"):
        ran = {n for r in records for n in r.get("ran", [])}
        idle = sorted({n for r in records for n in r.get("registered", [])} - ran)
        if idle:
            failed = True
            rows.append(f"| | FAIL | | | no lane runs {', '.join(idle)} |")
    started = [r["started"] for r in records]
    wall = round(time.time() - min(started)) if started else 0
    text = (
        f"## {title + ': ' if title else ''}lanes {'FAILED' if failed else 'passed'}\n\n"
        + "\n".join(rows)
        + f"\n\nFrom the first job's start to this summary: {wall // 60} min {wall % 60:02d} s.\n"
    )
    Path(args.out).write_text(text)
    print(text)
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("scope")
    p.add_argument("--scope", choices=["full", "auto"], default="full")
    p.add_argument("--base")
    p.add_argument("--lanes", default="", help="only these lanes, space-separated")
    p = sub.add_parser("ctest")
    p.add_argument("--build", type=Path, required=True)
    p.add_argument("--shards", type=int, required=True)
    p.add_argument("--index", type=int, required=True)
    p.add_argument("--costs", type=Path, required=True)
    p.add_argument("--log", required=True)
    p.add_argument("--select", action="append", default=[])
    p.add_argument("--run", action="append", default=[])
    p = sub.add_parser("journeys")
    p.add_argument("--lane", action="append", required=True)
    p.add_argument("--route")
    p.add_argument("--shards", type=int, required=True)
    p.add_argument("--index", type=int, required=True)
    p.add_argument("--worker", required=True)
    p.add_argument("--logs", required=True)
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--timeout", type=int, default=900)
    p = sub.add_parser("result")
    p.add_argument("--lane", required=True)
    p.add_argument("--shard", default="")
    p.add_argument("--outcome", required=True)
    p.add_argument("--started", type=float, required=True)
    p.add_argument("--logs", required=True)
    p = sub.add_parser("costs")
    p.add_argument("--out", required=True)
    p.add_argument("files", nargs="+")
    p = sub.add_parser("summary")
    p.add_argument("--results", required=True)
    p.add_argument("--needs", required=True)
    p.add_argument("--report-only", action="append", default=[], metavar="LANE")
    p.add_argument("--title", default="", help="what ran: the pushed commit's message")
    p.add_argument("--out", required=True)
    args = parser.parse_args()
    if "shards" in args and not 1 <= args.index <= args.shards:
        parser.error("--index runs from 1 to --shards")
    return globals()[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
