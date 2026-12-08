#!/usr/bin/env python3
"""Run a command in an owned Linux desktop session, never the user's.

    editor_ci_session.py --output NEW_DIR -- COMMAND [ARG...]

This is environment setup, not an alternative test runner: the command (an acceptance suite,
a shard of the journey list) owns its selection. No desktop IME consent or input-engine test
modes are enabled. All children receive a fresh home, explicit private bus addresses and a
software Wayland display; of the caller's environment they keep only the toolchain, build
cache and editor asset locations (PASSED).
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
STARTUP_SECONDS = 20

# This process runs only after the owned daemon has created its private socket.
# Check the address before constructing a Bus (which otherwise can use discovery).
INITIALIZE_IBUS = """
import os, sys, gi
gi.require_version('IBus', '1.0')
from gi.repository import IBus
assert os.environ['IBUS_ADDRESS'] == sys.argv[1]
assert IBus.get_address() == sys.argv[1], 'unexpected IBus discovery endpoint'
IBus.init()
bus = IBus.Bus.new()
assert bus.is_connected(), 'private IBus not connected'
assert bus.set_global_engine('xkb:us::eng'), 'private initial engine unavailable'
assert bus.get_global_engine().get_name() == 'xkb:us::eng'
print('private IBus initialized:', IBus.get_address(), flush=True)
"""

# A fresh Secret Service otherwise prompts Chrome to create a login collection,
# blocking cookie-key loading and navigation. Keep encryption, but provision only
# this private session's collection with a disposable random password.
CHECK_KEYRING = """
import os, sys, time, gi
from gi.repository import Gio, GLib
address = sys.argv[1]
assert os.environ['DBUS_SESSION_BUS_ADDRESS'] == address
bus = Gio.DBusConnection.new_for_address_sync(address,
    Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT |
    Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION, None, None)
def call(destination, path, interface, method, args):
    return bus.call_sync(destination, path, interface, method, args, None,
                         Gio.DBusCallFlags.NO_AUTO_START, 1000, None).unpack()
deadline = time.monotonic() + float(sys.argv[2])
while not call('org.freedesktop.DBus', '/org/freedesktop/DBus',
               'org.freedesktop.DBus', 'NameHasOwner',
               GLib.Variant('(s)', ('org.freedesktop.secrets',)))[0]:
    if time.monotonic() >= deadline:
        raise RuntimeError('private Secret Service did not register')
    time.sleep(.05)
path = call('org.freedesktop.secrets', '/org/freedesktop/secrets',
            'org.freedesktop.Secret.Service', 'ReadAlias',
            GLib.Variant('(s)', ('login',)))[0]
assert path != '/', 'private login collection missing'
locked = call('org.freedesktop.secrets', path, 'org.freedesktop.DBus.Properties',
              'Get', GLib.Variant('(ss)',
              ('org.freedesktop.Secret.Collection', 'Locked')))[0]
assert locked is False, 'private login collection locked'
print('private encrypted login collection ready', flush=True)
"""


# Toolchain, build cache and asset locations; never inherited display, input, configuration or
# test flags.
PASSED = (
    "PATH",
    "EMSDK",
    "EM_CONFIG",
    "EMSDK_NODE",
    "EM_COMPILER_WRAPPER",
    "CMAKE_GENERATOR",
    "CMAKE_C_COMPILER_LAUNCHER",
    "CMAKE_CXX_COMPILER_LAUNCHER",
    "CCACHE_DIR",
    "CCACHE_BASEDIR",
    "CCACHE_MAXSIZE",
    "LITRYN_FONT_BUNDLE",
    "LITRYN_EDITOR_ASSETS",
    "LITRYN_INSPECTION_ASSETS",
    "LITRYN_BROWSER_ASSETS",
)


def environment(scratch, output):
    env = {key: os.environ[key] for key in PASSED if key in os.environ}
    for key, name in (
        ("HOME", "home"),
        ("XDG_RUNTIME_DIR", "runtime"),
        ("XDG_CONFIG_HOME", "config"),
        ("XDG_CACHE_HOME", "cache"),
        ("XDG_DATA_HOME", "data"),
    ):
        directory = scratch / name
        directory.mkdir(mode=0o700)
        env[key] = str(directory)
    temporary = output / "test-tmp"
    temporary.mkdir(mode=0o700)
    env.update(
        TMPDIR=str(temporary),
        LANG="C.UTF-8",
        LC_ALL="C.UTF-8",
        PYTHONDONTWRITEBYTECODE="1",
        GSETTINGS_BACKEND="memory",
        WAYLAND_DISPLAY="litryn-ci",
        XDG_SESSION_TYPE="wayland",
        DBUS_SESSION_BUS_ADDRESS=f"unix:path={scratch}/runtime/dbus",
        DBUS_SYSTEM_BUS_ADDRESS=f"unix:path={scratch}/runtime/no-system-bus",
        IBUS_ADDRESS=f"unix:path={scratch}/runtime/ibus",
        IBUS_ADDRESS_FILE=str(scratch / "runtime/ibus-address"),
    )
    return env


class Session:
    def __init__(self, output, env):
        self.output, self.env = output, env
        self.children = []
        self.services = []
        self.active = []
        self.commands = []

    def start(self, name, command, service=False, input_bytes=None):
        print(f"{name}: {command}", flush=True)
        record = dict(name=name, command=list(map(str, command)))
        self.commands.append(record)
        try:
            with (self.output / f"{name}.log").open("w") as log:
                child = subprocess.Popen(
                    command,
                    cwd=ROOT,
                    env=self.env,
                    stdin=subprocess.PIPE if input_bytes is not None else subprocess.DEVNULL,
                    stdout=log,
                    stderr=subprocess.STDOUT,
                    start_new_session=True,
                )
        except OSError as error:
            record["error"] = str(error)
            raise
        self.children.append((child, record))
        self.active.append(child)
        record["pid"] = child.pid
        if service:
            self.services.append(child)
        if input_bytes is not None:
            try:
                child.stdin.write(input_bytes)
            finally:
                child.stdin.close()
        return child

    def healthy(self):
        for child in self.services:
            if child.poll() is not None:
                raise RuntimeError(f"owned session service {child.pid} exited {child.returncode}")

    def socket(self, path):
        deadline = time.monotonic() + STARTUP_SECONDS
        while True:
            self.healthy()
            if path.is_socket():
                return
            if time.monotonic() >= deadline:
                raise RuntimeError(f"private session socket not ready: {path}")
            time.sleep(0.05)

    def run(self, name, command, timeout=None):
        child = self.start(name, command)
        deadline = time.monotonic() + timeout if timeout else None
        while child.poll() is None:
            self.healthy()
            if deadline and time.monotonic() >= deadline:
                raise RuntimeError(f"{name} exceeded readiness deadline")
            time.sleep(0.05)
        code = child.returncode
        self.stop(child)
        if code:
            raise subprocess.CalledProcessError(code, command)

    def prepare(self):
        env = self.env
        for tool, flag in (
            ("weston", "--version"),
            ("dbus-daemon", "--version"),
            ("gnome-keyring-daemon", "--version"),
            ("ibus-daemon", "--version"),
            ("Xwayland", "-version"),
            ("google-chrome", "--version"),
            ("firefox", "--version"),
        ):
            self.run(tool + "-version", [tool, flag], STARTUP_SECONDS)
        self.run("Xwayland-help", ["Xwayland", "-help"], STARTUP_SECONDS)
        options = (self.output / "Xwayland-help.log").read_text()
        if "-glamor " not in options or "-geometry " not in options:
            raise RuntimeError(
                "Xwayland lacks -glamor/-geometry required by the ordinary Firefox driver"
            )
        runtime = Path(env["XDG_RUNTIME_DIR"])
        self.start(
            "dbus",
            [
                "dbus-daemon",
                "--session",
                "--nofork",
                "--address=" + env["DBUS_SESSION_BUS_ADDRESS"],
            ],
            service=True,
        )
        self.socket(runtime / "dbus")
        self.run(
            "dbus-ready",
            [
                "dbus-send",
                "--session",
                "--print-reply",
                "--dest=org.freedesktop.DBus",
                "/",
                "org.freedesktop.DBus.ListNames",
            ],
            STARTUP_SECONDS,
        )
        keyring = runtime / "keyring"
        keyring.mkdir(mode=0o700)
        env["GNOME_KEYRING_CONTROL"] = str(keyring)
        self.start(
            "keyring",
            [
                "gnome-keyring-daemon",
                "--foreground",
                "--unlock",
                "--components=secrets",
                "--control-directory",
                str(keyring),
            ],
            service=True,
            input_bytes=secrets.token_hex(32).encode(),
        )
        self.socket(keyring / "control")
        self.run(
            "keyring-ready",
            [
                sys.executable,
                "-c",
                CHECK_KEYRING,
                env["DBUS_SESSION_BUS_ADDRESS"],
                str(STARTUP_SECONDS),
            ],
            STARTUP_SECONDS,
        )
        self.start(
            "weston",
            [
                "weston",
                "--backend=headless-backend.so",
                "--renderer=pixman",
                "--socket=litryn-ci",
                "--idle-time=0",
                "--no-config",
            ],
            service=True,
        )
        self.socket(runtime / "litryn-ci")
        self.start(
            "ibus",
            [
                "ibus-daemon",
                "--single",
                "--panel=disable",
                "--config=disable",
                "--emoji-extension=disable",
                "--cache=none",
                "--address=" + env["IBUS_ADDRESS"],
            ],
            service=True,
        )
        self.socket(runtime / "ibus")
        self.run(
            "ibus-initialize",
            [sys.executable, "-c", INITIALIZE_IBUS, env["IBUS_ADDRESS"]],
            STARTUP_SECONDS,
        )
        self.run(
            "ibus-info", [sys.executable, "tests/ime_platform_keys.py", "info"], STARTUP_SECONDS
        )

    def stop(self, child):
        # Retire each owned process group promptly, including descendants left by
        # an exited leader. Do not keep stale PIDs for later cleanup.
        try:
            os.killpg(child.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            child.wait(timeout=3)
        except subprocess.TimeoutExpired:
            pass
        try:
            os.killpg(child.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        child.wait()
        self.active.remove(child)

    def close(self):
        for child in list(reversed(self.active)):
            self.stop(child)
        for child, record in self.children:
            record["exit"] = child.returncode


def unmount_below(scratch):
    """Detach what services the session's bus started mounted in its directories (the document
    portal's FUSE mount at runtime/doc), so that the directories can go."""
    prefix = str(scratch) + "/"
    with open("/proc/self/mounts") as mounts:
        points = [line.split()[1] for line in mounts if line.split()[1].startswith(prefix)]
    for point in sorted(points, reverse=True):
        for tool in ("fusermount3", "fusermount"):
            if shutil.which(tool):
                subprocess.run([tool, "-u", "-z", point], check=False)
                break


def execute(output, command):
    output.mkdir(parents=True, exist_ok=False)
    code = 1
    session = None
    result = {"status": "failed", "command": list(command), "osIme": "UNRUN"}
    previous = {}

    def interrupted(number, _frame):
        raise InterruptedError(number)

    try:
        for sig in (signal.SIGINT, signal.SIGTERM):
            previous[sig] = signal.signal(sig, interrupted)
        with tempfile.TemporaryDirectory(prefix="litryn-ci-") as directory:
            scratch = Path(directory)
            env = environment(scratch, output)
            session = Session(output, env)
            result["session"] = {
                key: env[key]
                for key in (
                    "HOME",
                    "XDG_RUNTIME_DIR",
                    "XDG_CONFIG_HOME",
                    "WAYLAND_DISPLAY",
                    "DBUS_SESSION_BUS_ADDRESS",
                    "IBUS_ADDRESS",
                )
            }
            try:
                session.run("source-head", ["git", "rev-parse", "HEAD"], STARTUP_SECONDS)
                session.run("source-state", ["git", "status", "--porcelain=v1"], STARTUP_SECONDS)
                session.prepare()
                session.run("command", command)
            finally:
                session.close()
                unmount_below(scratch)
        result["status"], code = "passed", 0
    except subprocess.CalledProcessError as error:
        code = error.returncode if error.returncode > 0 else 128 - error.returncode
        result["error"] = str(error)
    except InterruptedError as error:
        code = 128 + error.args[0]
        result["error"] = f"interrupted by signal {error.args[0]}"
    except (OSError, RuntimeError) as error:
        result["error"] = str(error)
    finally:
        for sig, handler in previous.items():
            signal.signal(sig, handler)
        result["exit"] = code
        result["commands"] = session.commands if session else []
        (output / "session.json").write_text(json.dumps(result, indent=2) + "\n")
        files = [
            p
            for p in output.rglob("*")
            if p.is_file()
            and p.relative_to(output).parts[0] != "test-tmp"
            and p.name != "hashes.json"
        ]
        hashes = {
            str(p.relative_to(output)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(files)
        }
        (output / "hashes.json").write_text(json.dumps(hashes, indent=2) + "\n")
    print(
        json.dumps({key: value for key, value in result.items() if key != "commands"}), flush=True
    )
    return code


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument(
        "--output", required=True, type=Path, help="new directory for the session's logs"
    )
    parser.add_argument("command", nargs="+", help="the command to run in the session")
    args = parser.parse_args()
    sys.exit(execute(args.output.resolve(), args.command))
