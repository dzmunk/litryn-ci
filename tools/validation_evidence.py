"""Attempt-local validation evidence. Logs and failures are never overwritten."""

from __future__ import annotations

from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time


def now() -> str:
    return datetime.now(timezone.utc).isoformat()


class Evidence:
    def __init__(self, directory: Path, root: Path, options: dict):
        directory.mkdir(parents=True, exist_ok=False)
        self.directory = directory

        def capture(args):
            return subprocess.run(
                args,
                cwd=root,
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                check=True,
            ).stdout.strip()

        self.report = {
            "schema": 1,
            "started": now(),
            "status": "running",
            "commit": capture(["git", "rev-parse", "HEAD"]),
            "tree": capture(["git", "rev-parse", "HEAD^{tree}"]),
            "worktree": capture(["git", "status", "--porcelain=v1"]),
            "options": options,
            "versions": {},
            "commands": [],
            "selections": [],
            "artifacts": [],
            "ci": {
                key: os.environ.get(key)
                for key in ("GITHUB_RUN_ID", "GITHUB_RUN_ATTEMPT", "GITHUB_SHA", "GITHUB_JOB")
            },
            "unrun": [
                "desktop IME (requires fresh consent)",
                "OS Save As",
                "browser UI zoom",
                "system HarfBuzz provider",
            ],
        }
        self.report["dirty"] = bool(self.report["worktree"])
        # Include untracked edits in identity; a dirty label alone cannot identify tested bytes.
        names = capture(["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"])
        digest = hashlib.sha256()
        for name in sorted(filter(None, names.split("\0"))):
            file = root / name
            digest.update(name.encode() + b"\0")
            digest.update(
                hashlib.sha256(file.read_bytes()).digest() if file.is_file() else b"missing"
            )
        self.report["sourceSha256"] = digest.hexdigest()
        for tool in (
            "cmake",
            "ctest",
            "gcc",
            "clang",
            "node",
            "npm",
            "emcc",
            "google-chrome",
            "firefox",
        ):
            executable = shutil.which(tool)
            version = None
            if executable:
                try:
                    probe = subprocess.run(
                        [executable, "--version"],
                        text=True,
                        stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT,
                        timeout=15,
                        check=False,
                    )
                    version = probe.stdout.strip()
                    if probe.returncode:
                        version = f"unavailable (exit {probe.returncode}): {version}"
                except (OSError, subprocess.TimeoutExpired) as error:
                    version = f"unavailable: {error}"
            self.report["versions"][tool] = version
        self.report["versions"]["python"] = sys.version
        self.flush()

    def flush(self):
        temporary = self.directory / "report.tmp"
        temporary.write_text(json.dumps(self.report, indent=2, default=str) + "\n")
        temporary.replace(self.directory / "report.json")

    def run(self, args: list[str], *, cwd: Path):
        index = len(self.report["commands"]) + 1
        entry = {
            "argv": args,
            "cwd": str(cwd),
            "started": now(),
            "status": "running",
            "log": f"{index:03d}.log",
        }
        self.report["commands"].append(entry)
        self.flush()
        start = time.monotonic()
        try:
            with (self.directory / entry["log"]).open("w") as log:
                with subprocess.Popen(
                    args,
                    cwd=cwd,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT,
                    text=True,
                    errors="replace",
                ) as child:
                    for line in child.stdout:
                        log.write(line)
                        print(line, end="", flush=True)
                        if line.startswith('{"suite":'):
                            entry["suiteResult"] = json.loads(line)
                    code = child.wait()
            entry.update(exit=code, status="passed" if code == 0 else "failed")
            if code:
                raise subprocess.CalledProcessError(code, args)
        except BaseException as error:
            entry.update(status="failed", error=str(error))
            raise
        finally:
            entry.update(finished=now(), elapsedSeconds=time.monotonic() - start)
            self.flush()

    def artifact(self, path: Path):
        self.report["artifacts"].append(
            {
                "path": str(path),
                "bytes": path.stat().st_size,
                "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
            }
        )
        self.flush()

    def selection(self, build: Path, profile: str, count: int):
        self.report["selections"].append({"build": str(build), "profile": profile, "count": count})
        cache = build / "CMakeCache.txt"
        self.artifact(cache)
        shutil.copyfile(cache, self.directory / f"cache-{len(self.report['selections'])}.txt")
        self.flush()

    def finish(self, status: str, error: str | None = None):
        self.report.update(status=status, finished=now(), error=error)
        self.flush()
