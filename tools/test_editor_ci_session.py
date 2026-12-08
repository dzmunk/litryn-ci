"""Execute the real session owner with disposable child/service fixtures."""

import contextlib
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import editor_ci_session as ci


FIXTURE = r"""
import json, os, signal, socket, subprocess, sys
from pathlib import Path
role, mode, output = sys.argv[1:4]
output = Path(output)
with (output / (role + '-observed.json')).open('w') as f:
    json.dump({'argv': sys.argv[4:], 'env': dict(os.environ), 'pid': os.getpid()}, f)
if role == 'Xwayland-help' and mode != 'incompatible-xwayland':
    print('-glamor [gl|es|off]\n-geometry WxH')
if role == 'keyring':
    password = sys.stdin.buffer.read()
    assert len(password) == 64 and all(c in b'0123456789abcdef' for c in password)
    assert password.decode() not in json.dumps(sys.argv)
if role == 'keyring-ready' and mode == 'locked-keyring':
    sys.exit(11)
if role in ('dbus', 'weston', 'ibus', 'keyring'):
    if mode == 'fail-' + role:
        print('deliberate startup failure', flush=True)
        sys.exit(17)
    if mode != 'unready-' + role:
        name = {'dbus': 'dbus', 'weston': 'litryn-ci', 'ibus': 'ibus', 'keyring': 'keyring/control'}[role]
        sock = socket.socket(socket.AF_UNIX)
        sock.bind(str(Path(os.environ['XDG_RUNTIME_DIR']) / name))
        sock.listen()
    while True:
        signal.pause()
if role == 'validation':
    print('first acceptance attempt', flush=True)
    if mode == 'signal':
        os.kill(os.getppid(), signal.SIGTERM)
        while True:
            signal.pause()
    if mode == 'test-failure':
        left = subprocess.Popen([sys.executable, '-c', 'import signal; signal.pause()'])
        (output / 'left-child.json').write_text(json.dumps({'pid': left.pid}))
    sys.exit(7 if mode == 'test-failure' else 0)
if role == 'build-prerequisites' and mode == 'preflight-failure':
    sys.exit(9)
"""


class EditorCiSessionTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="litryn-ci-control-")
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.output = self.directory / "result"
        self.fixture = self.directory / "fixture.py"
        self.fixture.write_text(FIXTURE)
        self.ambient = self.directory / "ambient"
        self.ambient.mkdir()
        self.sentinel = self.ambient / "keep"
        self.sentinel.write_text("unrelated session")
        self.popen = subprocess.Popen

    def execute(self, mode="pass"):
        def child(command, **kwargs):
            name = Path(kwargs["stdout"].name).stem
            if name == "weston-version" and mode == "missing-weston":
                raise FileNotFoundError("weston is missing")
            return self.popen(
                [
                    sys.executable,
                    str(self.fixture),
                    name,
                    mode,
                    str(self.output),
                    *map(str, command),
                ],
                **kwargs,
            )

        ambient = dict(
            HOME=str(self.ambient),
            XDG_RUNTIME_DIR=str(self.ambient),
            XDG_CONFIG_HOME=str(self.ambient),
            DISPLAY=":42",
            WAYLAND_DISPLAY="ambient-wayland",
            IBUS_ADDRESS="ambient-ibus",
            GNOME_KEYRING_CONTROL=str(self.ambient),
            IBUS_ADDRESS_FILE=str(self.sentinel),
            DBUS_SESSION_BUS_ADDRESS="ambient-bus",
            DBUS_SYSTEM_BUS_ADDRESS="ambient-system",
            GSETTINGS_BACKEND="dconf",
            LITRYN_ALLOW_DESKTOP_IME="1",
            LITRYN_EDITOR_HEADLESS="1",
            PYTHONPATH=str(self.ambient),
            GTK_IM_MODULE="ambient-input",
        )
        with (
            patch.dict(os.environ, ambient),
            patch.object(ci.subprocess, "Popen", child),
            patch.object(ci, "STARTUP_SECONDS", 0.5),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            code = ci.execute(self.output, 2)
        self.assertEqual(self.sentinel.read_text(), "unrelated session")
        report = json.loads((self.output / "session.json").read_text())
        self.assertEqual(report["exit"], code)
        self.assertFalse(Path(report["session"]["HOME"]).exists())
        for record in report["commands"]:
            if "pid" not in record:
                self.assertIn("error", record)
                continue
            self.assertIsNotNone(record.get("exit"), record)
            with self.assertRaises(ProcessLookupError):
                os.kill(record["pid"], 0)
        return code, report

    def test_full_both_real_driver_and_private_environment(self):
        code, report = self.execute()
        self.assertEqual(code, 0)
        self.assertEqual(report["status"], "passed")
        command = json.loads((self.output / "validation-observed.json").read_text())["argv"]
        self.assertEqual(command[:2], [sys.executable, "tools/validate.py"])
        self.assertEqual(command[-5:], ["editor-app", "--suite", "full", "--browser", "both"])
        self.assertEqual(command[command.index("--build-root") + 1], str(self.output / "build"))
        self.assertEqual(
            command[command.index("--evidence-dir") + 1], str(self.output / "evidence")
        )
        self.assertEqual(sum(c["name"] == "validation" for c in report["commands"]), 1)
        for observation in self.output.glob("*-observed.json"):
            observed = json.loads(observation.read_text())
            env = observed["env"]
            for name in (
                "DISPLAY",
                "LITRYN_ALLOW_DESKTOP_IME",
                "LITRYN_EDITOR_HEADLESS",
                "PYTHONPATH",
                "GTK_IM_MODULE",
            ):
                self.assertNotIn(name, env)
            self.assertNotIn(str(self.ambient), json.dumps(env))
            runtime = Path(env["XDG_RUNTIME_DIR"])
            self.assertEqual(env["IBUS_ADDRESS"], f"unix:path={runtime}/ibus")
            self.assertEqual(env["DBUS_SESSION_BUS_ADDRESS"], f"unix:path={runtime}/dbus")
            self.assertEqual(env["DBUS_SYSTEM_BUS_ADDRESS"], f"unix:path={runtime}/no-system-bus")
            self.assertEqual(env["GSETTINGS_BACKEND"], "memory")
            self.assertNotIn("--os-ime", observed["argv"])
        info = json.loads((self.output / "ibus-info-observed.json").read_text())["argv"]
        self.assertEqual(info[-2:], ["tests/ime_platform_keys.py", "info"])
        self.assertTrue((self.output / "hashes.json").is_file())
        names = [c["name"] for c in report["commands"]]
        self.assertLess(names.index("keyring-ready"), names.index("validation"))
        keyring = json.loads((self.output / "keyring-observed.json").read_text())
        self.assertIn("--foreground", keyring["argv"])
        self.assertNotIn("--password-store=basic", json.dumps(report))

    def test_keyring_failure_blocks_acceptance_and_cleans_owned_services(self):
        for mode in ("fail-keyring", "unready-keyring", "locked-keyring"):
            with self.subTest(mode=mode):
                self.output = self.directory / mode
                code, _ = self.execute(mode)
                self.assertNotEqual(code, 0)
                self.assertFalse((self.output / "validation.log").exists())

    def test_nonzero_acceptance_is_not_retried_or_masked(self):
        code, report = self.execute("test-failure")
        self.assertEqual(code, 7)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(sum(c["name"] == "validation" for c in report["commands"]), 1)
        self.assertIn("first acceptance attempt", (self.output / "validation.log").read_text())
        left = json.loads((self.output / "left-child.json").read_text())["pid"]
        state = Path(f"/proc/{left}/stat")
        if state.exists():
            self.assertEqual(
                state.read_text().split(") ", 1)[1][0], "Z", "left descendant still running"
            )

    def test_cleanup_failure_cannot_report_passed(self):
        close = ci.Session.close

        def failed_cleanup(session):
            close(session)
            raise RuntimeError("cleanup did not complete")

        with patch.object(ci.Session, "close", failed_cleanup):
            code, report = self.execute()
        self.assertEqual(code, 1)
        self.assertEqual(report["status"], "failed")
        self.assertIn("cleanup did not complete", report["error"])

    def test_missing_tool_fails_without_starting_services(self):
        code, report = self.execute("missing-weston")
        self.assertEqual(code, 1)
        self.assertIn("weston is missing", report["error"])
        self.assertFalse((self.output / "dbus.log").exists())
        self.assertFalse((self.output / "validation.log").exists())

    def test_incompatible_xwayland_fails_before_session_services(self):
        code, report = self.execute("incompatible-xwayland")
        self.assertEqual(code, 1)
        self.assertIn("Xwayland lacks -glamor/-geometry", report["error"])
        self.assertFalse((self.output / "dbus.log").exists())
        self.assertFalse((self.output / "validation.log").exists())

    def test_failed_startup_never_runs_acceptance(self):
        code, _ = self.execute("fail-weston")
        self.assertEqual(code, 1)
        self.assertFalse((self.output / "validation.log").exists())
        self.assertIn("deliberate startup failure", (self.output / "weston.log").read_text())

    def test_unready_service_is_bounded_and_never_runs_acceptance(self):
        code, report = self.execute("unready-ibus")
        self.assertEqual(code, 1)
        self.assertIn("socket not ready", report["error"])
        self.assertFalse((self.output / "ibus-initialize.log").exists())
        self.assertFalse((self.output / "validation.log").exists())

    def test_build_preflight_failure_starts_no_services(self):
        code, _ = self.execute("preflight-failure")
        self.assertEqual(code, 9)
        self.assertFalse((self.output / "dbus.log").exists())
        self.assertFalse((self.output / "validation.log").exists())

    def test_signal_cleans_only_owned_processes(self):
        with self.popen(
            [sys.executable, "-c", "import signal; signal.pause()"], start_new_session=True
        ) as unrelated:
            try:
                code, report = self.execute("signal")
                self.assertEqual(code, 128 + signal.SIGTERM)
                self.assertEqual(report["status"], "failed")
                self.assertIsNone(unrelated.poll())
            finally:
                unrelated.terminate()
                unrelated.wait(timeout=5)

    def test_refuses_existing_output_without_deleting_it(self):
        self.output.mkdir()
        keep = self.output / "keep"
        keep.write_text("earlier evidence")
        with self.assertRaises(FileExistsError):
            ci.execute(self.output, 2)
        self.assertEqual(keep.read_text(), "earlier evidence")

    def test_workflow_full_job_and_always_failure_artifacts(self):
        # Narrow checks supplement actionlint and execution; not a YAML parser.
        workflow = (ci.ROOT / ".github/workflows/native-ci.yml").read_text()
        job = workflow.split("\n  editor-full:\n")[1].split("\n  library-configurations:")[0]
        self.assertIn("name: editor-full\n    runs-on: ubuntu-26.04", job)
        self.assertIn("python3 tools/editor_ci_session.py --jobs 2", job)
        self.assertIn("set -euo pipefail", job)
        self.assertIn("if: always()\n        uses: actions/upload-artifact@v4", job)
        for path in (
            "litryn-editor-full-setup",
            "litryn-editor-full/evidence",
            "litryn-editor-full/identities",
            "litryn-editor-full/*.log",
        ):
            self.assertIn(path, job)
        self.assertIn("if-no-files-found: error", job)
        for forbidden in (
            "continue-on-error",
            "|| true",
            "LITRYN_ALLOW_DESKTOP_IME",
            "LITRYN_EDITOR_HEADLESS",
            "--os-ime",
        ):
            self.assertNotIn(forbidden, job)


if __name__ == "__main__":
    unittest.main()
