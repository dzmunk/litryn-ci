#!/usr/bin/env python3
"""Two CI choices: verified documentation only, or the complete existing suite."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

MAX_DIFF_BYTES = 8 * 1024 * 1024
MAX_CHANGES = 20000


def git(root, *args):
    return subprocess.run(
        ["git", *args],
        cwd=root,
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=30,
    ).stdout


def sha(value):
    if not isinstance(value, str) or not re.fullmatch(r"[0-9a-f]{40}", value) or value == "0" * 40:
        raise ValueError("missing/invalid/zero commit ID")
    return value


def documentation(path):
    # These locations are consumed as prose by check_docs.py, not by builds/packaging.
    return path in {"README.md", "AGENTS.md"} or bool(
        re.fullmatch(r"docs/[A-Za-z0-9][A-Za-z0-9_-]*\.md", path)
    )


def classify(root, event_name, event, expected, ref, output):
    record = {
        "event": event_name,
        "expected": expected,
        "ref": ref,
        "tested": None,
        "mode": "full",
        "reason": "",
        "comparisons": [],
        "changes": [],
    }
    try:
        tested = git(root, "rev-parse", "HEAD").decode().strip()
        record["tested"] = tested
        if tested != sha(expected):
            raise ValueError("checkout differs from event SHA")
        if git(root, "status", "--porcelain=v1", "-z"):
            raise ValueError("dirty checkout")
        if git(root, "rev-parse", "--is-shallow-repository").strip() != b"false":
            raise ValueError("shallow history")
        if event_name == "workflow_dispatch":
            raise ValueError("manual dispatch requires full validation")
        if not isinstance(event, dict):
            raise ValueError("invalid event object")
        if event_name == "push":
            before, after = sha(event["before"]), sha(event["after"])
            record.update(before=before, after=after)
            if git(root, "cat-file", "-t", before).strip() != b"commit":
                raise ValueError("push base is not a commit")
            if (
                event.get("created") is not False
                or event.get("deleted") is not False
                or event.get("forced") is not False
            ):
                raise ValueError("new/deleted/forced or ambiguous push")
            if after != tested or event.get("ref") != ref or not ref.startswith("refs/heads/"):
                raise ValueError("inconsistent push identity")
            git(root, "merge-base", "--is-ancestor", before, after)
            pairs = [(before, after)]
        elif event_name == "pull_request":
            pr = event["pull_request"]
            base, head = sha(pr["base"]["sha"]), sha(pr["head"]["sha"])
            record.update(base=base, head=head)
            if any(
                git(root, "cat-file", "-t", commit).strip() != b"commit" for commit in (base, head)
            ):
                raise ValueError("PR endpoints are not commits")
            number = event["number"]
            if (
                type(number) is not int
                or number < 1
                or ref != f"refs/pull/{number}/merge"
                or pr.get("merge_commit_sha") != tested
            ):
                raise ValueError("inconsistent PR merge identity")
            parents = git(root, "rev-list", "--parents", "-n", "1", tested).decode().split()
            if parents != [tested, base, head]:
                raise ValueError("checkout is not the expected PR merge result")
            bases = git(root, "merge-base", "--all", base, head).decode().split()
            if len(bases) != 1:
                raise ValueError("ambiguous PR merge base")
            record["mergeBase"] = sha(bases[0])
            # Complete PR, actual integration result, and changes inherited from its base.
            pairs = [(bases[0], head), (base, tested), (head, tested)]
        else:
            raise ValueError("unknown event requires full validation")
        for index, (before, after) in enumerate(pairs):
            raw = output / f"diff-{index}.raw"
            with raw.open("xb") as stream:
                subprocess.run(
                    [
                        "git",
                        "diff",
                        "--raw",
                        "--no-abbrev",
                        "--no-renames",
                        "--no-ext-diff",
                        "--no-textconv",
                        "-z",
                        before,
                        after,
                        "--",
                    ],
                    cwd=root,
                    stdout=stream,
                    stderr=subprocess.PIPE,
                    check=True,
                    timeout=30,
                )
            record["comparisons"].append({"before": before, "after": after, "raw": raw.name})
            if raw.stat().st_size > MAX_DIFF_BYTES:
                raise ValueError("diff byte limit exceeded; full raw record retained")
            fields = raw.read_bytes().split(b"\0")
            if fields.pop() != b"" or len(fields) % 2:
                raise ValueError("malformed raw diff")
            for header, path in zip(fields[::2], fields[1::2]):
                match = re.fullmatch(
                    rb":([0-7]{6}) ([0-7]{6}) [0-9a-f]{40} [0-9a-f]{40} ([A-Z])", header
                )
                if not match or not path:
                    raise ValueError("unrecognized raw diff record")
                old, new, status = [v.decode("ascii") for v in match.groups()]
                record["changes"].append(
                    {
                        "comparison": index,
                        "path": os.fsdecode(path),
                        "oldMode": old,
                        "newMode": new,
                        "status": status,
                    }
                )
                if len(record["changes"]) > MAX_CHANGES:
                    raise ValueError("change limit exceeded; full raw record retained")
        if not record["changes"]:
            raise ValueError("empty change is not verified documentation")
        for change in record["changes"]:
            modes = (change["oldMode"], change["newMode"])
            if (
                not documentation(change["path"])
                or change["status"] not in {"A", "M", "D"}
                or any(mode not in {"000000", "100644"} for mode in modes)
            ):
                raise ValueError("non-documentation path or file type/mode change")
        record.update(
            mode="docs-only",
            reason="all complete comparisons contain only allowed regular documentation",
        )
    except (ValueError, KeyError, TypeError, OSError, subprocess.SubprocessError) as error:
        record["reason"] = f"{type(error).__name__}: {error}"
    return record


def write_json(path, value):
    with path.open("x") as stream:
        stream.write(json.dumps(value, indent=2, ensure_ascii=True) + "\n")


def workflow_jobs(path):
    """Read only this workflow's explicit job keys; unfamiliar syntax fails closed."""
    text = path.read_text().split("\njobs:\n")
    if len(text) != 2:
        raise ValueError("expected one explicit jobs mapping")
    jobs = []
    for line in text[1].splitlines():
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        indent = len(line) - len(line.lstrip())
        if indent == 2:
            match = re.fullmatch(r"  ([A-Za-z_][A-Za-z0-9_-]*):", line)
            if not match:
                raise ValueError("unsupported job declaration")
            jobs.append(match[1])
        elif indent < 2:
            raise ValueError("unexpected workflow mapping")
    if len(jobs) != len(set(jobs)) or not {"ci-selection", "ci-result"} < set(jobs):
        raise ValueError("invalid workflow job membership")
    return set(jobs)


def final_result(needs, jobs):
    required = jobs - {"ci-result"}
    record = {"status": "failed", "mode": None, "outcomes": {}, "reason": ""}
    try:
        if not isinstance(needs, dict) or set(needs) != required:
            raise ValueError("missing or unexpected job outcomes")
        record["outcomes"] = {name: needs[name].get("result") for name in sorted(required)}
        selection = needs["ci-selection"]
        mode = selection.get("outputs", {}).get("mode")
        record["mode"] = mode
        if selection.get("result") != "success" or mode not in {"docs-only", "full"}:
            raise ValueError("classification/documentation checks failed or mode is invalid")
        expected = "skipped" if mode == "docs-only" else "success"
        for name in sorted(required - {"ci-selection"}):
            if needs[name].get("result") != expected:
                raise ValueError(f"{name}: expected {expected}, got {needs[name].get('result')}")
        record.update(
            status="passed",
            reason=(
                "Documentation checks passed; full validation NOT RUN"
                if mode == "docs-only"
                else "All required validation jobs succeeded"
            ),
        )
    except (ValueError, TypeError, AttributeError) as error:
        record["reason"] = str(error)
    return record


def check_documentation(root, selection):
    if selection["tested"] != git(root, "rev-parse", "HEAD").decode().strip():
        raise ValueError("selection does not describe this checkout")
    commands = [
        [sys.executable, "-B", str(root / "tools/check_docs.py")],
        [sys.executable, "-B", str(root / "tools/validate.py"), "current-state"],
    ]
    for pair in selection["comparisons"]:
        commands.append(
            [
                "git",
                "diff",
                "--no-ext-diff",
                "--no-textconv",
                "--check",
                sha(pair["before"]),
                sha(pair["after"]),
                "--",
            ]
        )
    if not selection["comparisons"]:
        # Unavailable history already selected full; check the available commit too.
        commands.append(
            ["git", "show", "--format=", "--no-ext-diff", "--no-textconv", "--check", "HEAD", "--"]
        )
    for command in commands:
        result = subprocess.run(
            command,
            cwd=root,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
            timeout=60,
        )
        print(
            json.dumps({"command": command, "exit": result.returncode, "output": result.stdout}),
            flush=True,
        )
        if result.returncode:
            raise subprocess.CalledProcessError(result.returncode, command)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("select")
    p.add_argument("--output", type=Path, required=True)
    p = sub.add_parser("docs")
    p.add_argument("--selection", type=Path, required=True)
    p = sub.add_parser("result")
    p.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = Path.cwd()
    if args.command == "select":
        args.output.mkdir(parents=True, exist_ok=False)
        event_error = "invalid/null event"
        try:
            event = json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text())
        except (KeyError, OSError, ValueError) as error:
            event = None
            event_error = str(error)
        record = classify(
            root,
            os.environ.get("GITHUB_EVENT_NAME"),
            event,
            os.environ.get("GITHUB_SHA"),
            os.environ.get("GITHUB_REF", ""),
            args.output,
        )
        if event is None:
            record.update(mode="full", reason=f"event unavailable: {event_error}")
        write_json(args.output / "selection.json", record)
        if os.environ.get("GITHUB_OUTPUT"):
            with Path(os.environ["GITHUB_OUTPUT"]).open("a") as stream:
                stream.write(f"mode={record['mode']}\n")
        print(json.dumps({key: record[key] for key in ("event", "tested", "mode", "reason")}))
    elif args.command == "docs":
        check_documentation(root, json.loads(args.selection.read_text()))
    else:
        try:
            needs = json.loads(os.environ["LITRYN_CI_NEEDS"])
            record = final_result(needs, workflow_jobs(root / ".github/workflows/native-ci.yml"))
        except (KeyError, OSError, ValueError) as error:
            record = {"status": "failed", "reason": str(error)}
        record["tested"] = os.environ.get("GITHUB_SHA")
        write_json(args.output, record)
        print(json.dumps(record))
        if os.environ.get("GITHUB_STEP_SUMMARY"):
            with Path(os.environ["GITHUB_STEP_SUMMARY"]).open("a") as stream:
                stream.write(
                    f"CI result: {record['status']}. See result.json for the recorded decision.\n"
                )
                if record.get("mode") == "docs-only" and record["status"] == "passed":
                    stream.write(
                        "Full native/provider/Wasm/browser validation: **NOT RUN** (verified docs-only change).\n"
                    )
        return 0 if record["status"] == "passed" else 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
