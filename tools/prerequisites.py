"""Read-only metadata for the validation driver's explicit preflight selections.

No build/SDK/package commands run here. Probes are bounded version queries or
fixed in-memory capability checks; SDK and npm configuration is read as data.
"""

from __future__ import annotations

import ast
import json
import os
from pathlib import Path
import platform
import re
import selectors
import shutil
import subprocess
import sys
import time

PROBE_LIMIT = 8192
PROBE_TIMEOUT = 5
NODE_CAPABILITIES = "console.log(JSON.stringify({typescript:!!process.features.typescript,websocket:typeof WebSocket==='function'}))"
# Import metadata only. In particular, never import the test driver or call IBus.init/Bus.
DISPLAY_LIBRARIES = "import gi,ctypes; gi.require_version('IBus','1.0'); from gi.repository import IBus; ctypes.CDLL('libX11.so.6'); ctypes.CDLL('libXtst.so.6'); print(gi.__version__)"


def probe(argv: list[str]) -> dict:
    """Bound time AND capture size (communicate(timeout) alone is unbounded)."""
    data = bytearray()
    try:
        with subprocess.Popen(
            argv,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
        ) as child:
            try:
                with selectors.DefaultSelector() as streams:
                    streams.register(child.stdout, selectors.EVENT_READ)
                    deadline = time.monotonic() + PROBE_TIMEOUT
                    while streams.get_map():
                        left = deadline - time.monotonic()
                        if left <= 0:
                            raise TimeoutError("metadata probe timed out")
                        for key, _ in streams.select(min(left, 0.1)):
                            chunk = os.read(key.fd, min(4096, PROBE_LIMIT + 1 - len(data)))
                            if not chunk:
                                streams.unregister(key.fileobj)
                            else:
                                data.extend(chunk)
                                if len(data) > PROBE_LIMIT:
                                    raise ValueError("metadata probe exceeded output limit")
                    code = child.wait(timeout=max(0.01, deadline - time.monotonic()))
                if code:
                    return {
                        "status": "unverified",
                        "reason": f"metadata probe exited {code}",
                        "output": "",
                        "exit": code,
                    }
                return {
                    "status": "available",
                    "reason": "metadata probe only",
                    "output": data.decode("utf-8", errors="replace").strip(),
                }
            except (OSError, ValueError, TimeoutError, subprocess.TimeoutExpired) as error:
                child.kill()
                child.wait()
                return {"status": "unverified", "reason": str(error), "output": ""}
    except OSError as error:
        return {"status": "unverified", "reason": str(error), "output": ""}


def read(path: Path) -> str:
    with path.open("rb") as stream:
        data = stream.read(2 * 1024 * 1024 + 1)
    if len(data) > 2 * 1024 * 1024:
        raise ValueError(f"oversized metadata: {path}")
    return data.decode("utf-8")


def version(text: str) -> str | None:
    match = re.search(r"(?<!\d)(\d+\.\d+(?:\.\d+)*)(?!\d)", text)
    return match[1] if match else None


def meets(actual: str, minimum: str) -> bool:
    a, b = (tuple(map(int, v.split("."))) for v in (actual, minimum))
    return a + (0,) * (len(b) - len(a)) >= b + (0,) * (len(a) - len(b))


def engine_status(actual: str | None, constraint: str) -> str:
    """Only the simple ranges used by current package metadata; fail closed on others."""
    if not actual:
        return "unverified"
    choices = constraint.split(" || ")
    results = []
    for choice in choices:
        match = re.fullmatch(r"(>=|\^)([\d.]+)", choice)
        if not match:
            return "unverified"
        lower = match[2]
        if match[1] == "^" and lower.split(".")[0] == "0":
            return "unverified"
        results.append(
            meets(actual, lower)
            and (match[1] != "^" or actual.split(".")[0] == lower.split(".")[0])
        )
    return "available" if any(results) else "mismatch"


def collect(
    root: Path,
    args,
    *,
    which=shutil.which,
    run_probe=probe,
    environ=None,
    system=None,
    machine=None,
) -> dict:
    env = os.environ if environ is None else environ
    system = platform.system() if system is None else system
    machine = platform.machine() if machine is None else machine
    rows = []
    setup = "docs/VALIDATION.md and docs/EDITOR_GUIDE.md; install prerequisites explicitly"

    def row(name, needed, found, constraint, status, reason, pointer=setup, observed=None):
        rows.append(
            dict(
                name=name,
                neededFor=needed,
                found=str(found) if found else None,
                constraint=constraint,
                version=observed,
                status=status,
                reason=reason,
                setup=pointer,
            )
        )

    def tool(name, needed, minimum=None, argv=("--version",)):
        found = which(name)
        constraint = f">={minimum}" if minimum else "available; no formal numeric minimum declared"
        if not found:
            row(name, needed, None, constraint, "missing", "executable not on PATH")
            return None
        result = run_probe([found, *argv])
        observed = version(result["output"]) if result["status"] == "available" else None
        status = (
            result["status"]
            if result["status"] != "available"
            else (
                "unverified"
                if observed is None
                else "mismatch"
                if minimum and not meets(observed, minimum)
                else "available"
            )
        )
        row(
            name,
            needed,
            found,
            constraint,
            status,
            (
                "version not recognized"
                if observed is None and result["status"] == "available"
                else result["reason"]
            )
            if status != "mismatch"
            else "version below required minimum",
            observed=observed,
        )
        return found

    def compiler(name, needed):
        # Do not accidentally initialize an SDK/package wrapper via CC or CXX.
        if not re.fullmatch(
            r"(?:.*-)?(?:gcc|g\+\+|clang(?:\+\+)?|cc|c\+\+)(?:-[\d.]+)?(?:\.exe)?", Path(name).name
        ):
            row(
                name,
                needed,
                which(name),
                "native GCC/Clang-style version probe",
                "unverified",
                "compiler wrapper not probed; use the Wasm selection for Emscripten",
            )
        else:
            tool(name, needed)

    def resource(name, path, needed, constraint="present; full conformance audit remains separate"):
        row(
            name,
            needed,
            path,
            constraint,
            "available" if path.is_file() else "missing",
            "read-only file presence",
        )

    def metadata(name, action):
        try:
            action()
        except (OSError, ValueError, KeyError, TypeError, AttributeError, SyntaxError) as error:
            row(name, args.selection, None, "readable owning metadata", "unverified", str(error))

    selection = args.selection
    editor = selection == "editor-app"
    wasm = selection in ("inspection-wasm", "wasm") or editor
    native = selection in ("native", "harfbuzz")
    minimum = None

    def cmake_requirement():
        nonlocal minimum
        sources = [root / "CMakeLists.txt"]
        if wasm:
            sources.append(root / "wasm/inspection/CMakeLists.txt")
        versions = [
            re.search(r"cmake_minimum_required\(VERSION ([\d.]+)", read(p))[1] for p in sources
        ]
        minimum = max(versions, key=lambda v: tuple(map(int, v.split("."))))

    metadata("CMake contract", cmake_requirement)
    row(
        "python",
        "validation driver",
        sys.executable,
        "running interpreter",
        "available",
        "driver already imported; no compilation claim",
        observed=platform.python_version(),
    )
    tool("cmake", selection, minimum)
    generator = env.get("CMAKE_GENERATOR", "Unix Makefiles")
    if generator not in ("Unix Makefiles", "Ninja"):
        row(
            "generator",
            selection,
            generator,
            "Unix Makefiles or Ninja",
            "unverified",
            "generator prerequisites not characterized",
        )
    else:
        tool("ninja" if generator == "Ninja" else "make", "CMake build backend")
    if selection in ("native", "wasm", "harfbuzz"):
        tool("ctest", "selected test runner", minimum)
    compilers = []
    if selection == "core":
        compilers = [args.compiler or env.get("CC", "gcc")]
    elif selection == "native":
        compilers = [args.lane.split("-")[0]] if args.lane else ["gcc", "clang"]
    elif editor or selection == "harfbuzz":
        compilers = ["gcc"]
    for cc in compilers:
        compiler(cc, "C17 compiler (capability requires actual compilation)")
    if native or editor or selection == "wasm":
        for name in (
            "utf8proc/utf8proc.c",
            "sheenbidi/Source/SheenBidi.c",
            "libunibreak/src/linebreak.c",
        ):
            resource(name, root / "dependencies" / name, "retained native profile providers")
    if wasm:

        def sdk():
            emcc, emcmake = which("emcc"), which("emcmake")
            for name, found in [("emcc", emcc), ("emcmake", emcmake)]:
                row(
                    name,
                    "inspection reader" if editor else selection,
                    found,
                    "configured Emscripten; 6.0.9 is an acceptance witness, not an enforced minimum",
                    "available" if found else "missing",
                    "path only; SDK commands are never executed",
                )
            if not emcc:
                return
            directory = Path(emcc).resolve().parent
            observed = version(read(directory / "emscripten-version.txt"))
            row(
                "Emscripten version",
                selection,
                directory,
                "no formal numeric constraint",
                "available" if observed else "unverified",
                "read SDK version file",
                observed=observed,
            )
            if emcmake and Path(emcmake).resolve().parent != directory:
                row(
                    "SDK association",
                    selection,
                    emcmake,
                    "same SDK as emcc",
                    "mismatch",
                    "emcc/emcmake roots differ",
                )
            config = Path(env.get("EM_CONFIG", directory.parent.parent / ".emscripten"))
            # Accept literal configuration only, without executing SDK Python code.
            values = {}
            for node in ast.parse(read(config)).body:
                if (
                    isinstance(node, ast.Assign)
                    and len(node.targets) == 1
                    and isinstance(node.targets[0], ast.Name)
                ):
                    key = node.targets[0].id
                    if key in ("LLVM_ROOT", "BINARYEN_ROOT", "NODE_JS"):
                        value = ast.literal_eval(node.value)
                        if isinstance(value, list) and len(value) == 1:
                            value = value[0]
                        values[key] = Path(value.replace("$CFGDIR", str(config.parent)))
            for key, suffix in [
                ("LLVM_ROOT", "clang"),
                ("BINARYEN_ROOT", "bin/wasm-opt"),
                ("NODE_JS", ""),
            ]:
                p = values[key] / suffix if suffix else values[key]
                resource("SDK " + key, p, "configured SDK tools", "configured executable exists")
                if p.is_file() and not os.access(p, os.X_OK):
                    row(
                        "SDK executable " + key,
                        selection,
                        p,
                        "executable",
                        "mismatch",
                        "not executable",
                    )

        metadata("Emscripten configuration", sdk)
        tool("node", "Wasm runtime")
    if editor or selection == "harfbuzz":
        provider = args.provider or "vendored"

        def harfbuzz():
            pin = re.search(r"harfbuzz=([\d.]+)", read(root / "cmake/Providers.cmake"))[1]
            if provider == "system":
                pc = tool("pkg-config", "exact system HarfBuzz discovery")
                if pc:
                    exists = run_probe([pc, "--exists", "harfbuzz"])
                    if exists["status"] != "available":
                        row(
                            "system HarfBuzz",
                            selection,
                            pc,
                            "==" + pin,
                            "missing" if exists.get("exit") == 1 else "unverified",
                            "pkg-config package absent"
                            if exists.get("exit") == 1
                            else exists["reason"],
                            "docs/TYPESETTING.md; install the exact system development package",
                        )
                        return
                    result = run_probe([pc, "--modversion", "harfbuzz"])
                    observed = version(result["output"])
                    # pkg-config's documented nonzero modversion result means unavailable
                    # metadata, not proof of any replacement provider.
                    status = (
                        "unverified"
                        if result["status"] != "available"
                        else (
                            "unverified"
                            if not observed
                            else "available"
                            if observed == pin
                            else "mismatch"
                        )
                    )
                    row(
                        "system HarfBuzz",
                        selection,
                        pc,
                        "==" + pin,
                        status,
                        result["reason"]
                        if status == "unverified"
                        else "installed version differs from contract"
                        if status == "mismatch"
                        else "pkg-config package metadata only",
                        "docs/TYPESETTING.md; install the exact system development package",
                        observed,
                    )
            else:
                compiler(env.get("CXX", "c++"), "vendored HarfBuzz C++11 compiler")
                manifest = root / "dependencies/harfbuzz/LITRYN_MANIFEST.json"
                observed = json.loads(read(manifest))["version"]
                row(
                    "vendored HarfBuzz",
                    selection,
                    manifest,
                    "==" + pin,
                    "available" if observed == pin else "mismatch",
                    "pin metadata; no conformance audit",
                    observed=observed,
                )
                resource(
                    "HarfBuzz source", root / "dependencies/harfbuzz/src/hb-shape.cc", selection
                )

        metadata("HarfBuzz metadata", harfbuzz)
    if editor:
        row(
            "LuaJIT platform",
            selection,
            system + "/" + machine,
            "native Linux x86-64 GCC/Clang, GC64; cmake/LuaJIT.cmake",
            "available"
            if system == "Linux" and machine.lower() in ("x86_64", "amd64")
            else "mismatch",
            "host platform only; cross compilation/linkage not verified",
        )
        make = tool("gmake" if which("gmake") else "make", "LuaJIT upstream GNU make")
        if make:
            result = run_probe([make, "--version"])
            row(
                "GNU make",
                "LuaJIT",
                make,
                "GNU make",
                "available"
                if result["status"] == "available" and "GNU Make" in result["output"]
                else "unverified",
                "LuaJIT requires GNU make, not merely an executable named make",
            )

        def lua():
            p = root / "dependencies/luajit/LITRYN_MANIFEST.json"
            pin = json.loads(read(p))["version"]
            row(
                "LuaJIT pin", selection, p, pin, "available", "manifest identity only", observed=pin
            )
            resource("LuaJIT source", root / "dependencies/luajit/src/lj_api.c", selection)

        metadata("LuaJIT metadata", lua)

        def packages():
            package_root = root / "apps/editor"
            package = json.loads(read(package_root / "package.json"))
            lock = json.loads(read(package_root / "package-lock.json"))["packages"]
            for group in ("dependencies", "devDependencies"):
                if package.get(group, {}) != lock[""].get(group, {}):
                    row(
                        "package lock",
                        selection,
                        package_root,
                        "package.json agrees with lock root",
                        "mismatch",
                        group + " differ",
                    )
            node = which("node")
            node_version = next((r["version"] for r in rows if r["name"] == "node"), None)
            if node:
                result = run_probe([node, "--input-type=module", "-e", NODE_CAPABILITIES])
                try:
                    capabilities = json.loads(result["output"])
                    okay = capabilities.get("typescript") and capabilities.get("websocket")
                except (ValueError, AttributeError):
                    okay = False
                row(
                    "Node capabilities",
                    selection,
                    node,
                    "built-in TypeScript stripping and WebSocket used by current tests",
                    "available" if okay and result["status"] == "available" else "unverified",
                    "in-memory capability query; no app imports",
                )
            npm = which("npm")
            if not npm:
                row(
                    "npm",
                    "explicit locked bootstrap and acceptance scripts",
                    None,
                    "available",
                    "missing",
                    "executable not on PATH",
                )
            else:

                def npm_metadata():
                    npm_file = Path(npm).resolve().parent.parent / "package.json"
                    info = json.loads(read(npm_file))
                    row(
                        "npm",
                        "explicit locked bootstrap and acceptance scripts",
                        npm,
                        "installed CLI metadata",
                        "available" if version(info.get("version", "")) else "unverified",
                        "package metadata only; npm never executed",
                        observed=info.get("version"),
                    )
                    engine = info.get("engines", {}).get("node")
                    if engine:
                        row(
                            "npm Node engine",
                            selection,
                            node,
                            engine,
                            engine_status(node_version, engine),
                            "constraint from installed npm package.json",
                            observed=node_version,
                        )

                metadata("npm metadata", npm_metadata)
            node_os = {"Linux": "linux", "Darwin": "darwin", "Windows": "win32"}.get(
                system, system.lower()
            )
            node_cpu = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64"}.get(
                machine.lower(), machine.lower()
            )
            for name, info in lock.items():
                if not name or (
                    info.get("optional")
                    and (
                        node_os not in info.get("os", [node_os])
                        or node_cpu not in info.get("cpu", [node_cpu])
                    )
                ):
                    continue
                installed = package_root / name / "package.json"
                observed = None
                try:
                    observed = json.loads(read(installed))["version"]
                    status = "available" if observed == info["version"] else "mismatch"
                except FileNotFoundError:
                    status = "missing"
                except (OSError, ValueError, KeyError):
                    status = "unverified"
                row(
                    name,
                    "locked frontend dependencies",
                    installed,
                    "==" + info["version"],
                    status,
                    "installed metadata only; package contents/binaries not certified",
                    "npm --prefix apps/editor ci --ignore-scripts",
                    observed,
                )
                for command, entry in info.get("bin", {}).items():
                    resource(
                        name + " executable " + command,
                        package_root / name / entry,
                        "locked package CLI entry point",
                    )
                    resource(
                        "npm link " + command,
                        package_root / "node_modules/.bin" / command,
                        "npm run executable resolution",
                    )
                engine = info.get("engines", {}).get("node")
                if engine:
                    status = engine_status(node_version, engine)
                    row(
                        name + " Node engine",
                        selection,
                        node,
                        engine,
                        status,
                        "constraint from package-lock.json",
                        observed=node_version,
                    )

        metadata("frontend metadata", packages)
        for name in (
            "Tinos-Regular.ttf",
            "Tinos-Bold.ttf",
            "Tinos-Italic.ttf",
            "Tinos-BoldItalic.ttf",
        ):
            resource(name, root / "dependencies/fonts/tinos" / name, "the release's default family")
        if args.suite != "unit":
            browsers = ["google-chrome", "firefox"] if args.browser == "both" else [args.browser]
            for browser in browsers:
                tool(browser, args.suite + " ordinary browser acceptance")
            if "firefox" in browsers:
                tool("Xwayland", "ordinary Firefox nested display", argv=("-version",))
                py = which("python3")
                if py:
                    result = run_probe([py, "-B", "-c", DISPLAY_LIBRARIES])
                    row(
                        "GI/IBus typelib/X11/XTEST libraries",
                        "ordinary Firefox driver",
                        py,
                        "loadable metadata/libraries",
                        result["status"],
                        result["reason"],
                        observed=version(result["output"]),
                    )
                else:
                    row(
                        "python3",
                        "ordinary Firefox driver",
                        None,
                        "available",
                        "missing",
                        "executable not on PATH",
                    )
                socket = Path(env.get("WAYLAND_DISPLAY", "wayland-0"))
                if not socket.is_absolute():
                    socket = Path(env.get("XDG_RUNTIME_DIR", "/nonexistent")) / socket
                row(
                    "Wayland session",
                    "nested Xwayland",
                    socket,
                    "existing Wayland socket",
                    "available" if socket.is_socket() else "missing",
                    "socket presence only; no display connection",
                )
                row(
                    "IBus session",
                    "ordinary Firefox driver info/focus",
                    None,
                    "session checked by actual browser driver",
                    "unverified",
                    "preflight deliberately does not connect to IBus; ordinary Firefox readiness remains unverified",
                )
    problems = sum(r["status"] != "available" for r in rows)
    return {
        "schema": 1,
        "selection": selection,
        "lane": args.lane,
        "compiler": args.compiler,
        "suite": args.suite,
        "browser": args.browser,
        "provider": args.provider,
        "status": "unmet" if problems else "available",
        "exitCode": 1 if problems else 0,
        "requirements": rows,
        "outputs": [
            "Worker, inspection reader and app are future build outputs; no existing assets are inspected or certified."
        ]
        if editor
        else [],
        "qualifications": [
            "Metadata only: no compile/link, conformance, test or browser-launch proof.",
            "Desktop IME UNRUN (fresh consent); OS Save As and browser UI zoom UNRUN.",
            "Hosted Actions availability is not discoverable by this offline report.",
        ],
    }


def render(report: dict) -> str:
    lines = [
        f"Prerequisites: {report['selection']} — {report['status']} (exit {report['exitCode']})"
    ]
    for r in report["requirements"]:
        lines.append(
            f"{r['status'].upper()}: {r['name']} for {r['neededFor']}; found={r['found'] or '-'}; version={r['version'] or '-'}; requires {r['constraint']}; {r['reason']}; setup: {r['setup']}"
        )
    return "\n".join(lines + report["outputs"] + report["qualifications"])
