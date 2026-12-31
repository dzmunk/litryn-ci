#!/usr/bin/env python3
"""Litryn validation driver.

Focused profiles are intended for the edit loop. Native is the normal pre-review
native gate. Changed runs source-tree checks that do not require a configured
build. The full release-grade policy remains documented in docs/VALIDATION.md.
"""

from __future__ import annotations

import sys

# Also cover standard-library imports when PYTHONPYCACHEPREFIX is configured.
sys.dont_write_bytecode = True

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
from validation_evidence import Evidence

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BUILD_ROOT = ROOT / "build-validation"
EVIDENCE = None
PROFILE_LABELS = {
    "all": None,
    "luajit": "runtime",
    "parser": "parser",
    "authored": "authored",
    "typesetting": "typesetting",
    "linebreak": "linebreak",
    "lineflow": "lineflow",
    "line_reconstruct": "line_reconstruct",
    "line_discretionary": "line_discretionary",
    "line_compose": "line_compose",
    "justification": "justification",
    "tracking": "tracking",
    "margin_protrusion": "margin_protrusion",
    "line_geometry": "line_geometry",
    "block_layout": "block_layout",
    "pagination": "pagination",
    "glyph_geometry": "glyph_geometry",
    "text_display": "text_display",
    "native_publication": "text_display",
    "font_expansion": "font_expansion|^justification$",
    "hyphenation": "hyphenation",
    "hyphenation_liang": "hyphenation_liang|^hyphenation$",
    "paragraph_optimizer": "paragraph_optimizer",
    "paragraph_optimizer_fast": "paragraph_optimizer_fast",
    "harfbuzz": "harfbuzz",
    "editor": "editor",
    "integration": "integration",
    "benchmark": "benchmark",
}


def validation_options(
    *, benchmarks: bool = False, parse_dump: bool = False, unicode_probe: bool = False
) -> list[str]:
    if benchmarks and parse_dump and unicode_probe:
        return ["-DLITRYN_PROFILE=release"]
    options = ["-DLITRYN_PROFILE=native"]
    for name, enabled in (
        ("BENCHMARKS", benchmarks),
        ("PARSE_DUMP", parse_dump),
        ("UNICODE_PROBE", unicode_probe),
    ):
        options.append(f"-DLITRYN_BUILD_{name}={'ON' if enabled else 'OFF'}")
    return options


def run(args: list[str], *, cwd: Path = ROOT) -> None:
    print("+", " ".join(args), flush=True)
    if EVIDENCE is None:
        subprocess.run(args, cwd=cwd, check=True)
    else:
        EVIDENCE.run(args, cwd=cwd)


def require(program: str) -> str:
    path = shutil.which(program)
    if path is None:
        raise SystemExit(f"required program not found: {program}")
    return path


def configure(
    build_dir: Path, *, compiler: str, build_type: str, extra: list[str] | None = None
) -> None:
    cc = require(compiler)
    args = [
        require("cmake"),
        "-S",
        str(ROOT),
        "-B",
        str(build_dir),
        f"-DCMAKE_BUILD_TYPE={build_type}",
        f"-DCMAKE_C_COMPILER={cc}",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    ]
    if extra:
        args.extend(extra)
    run(args)


def build(build_dir: Path, jobs: int) -> None:
    run([require("cmake"), "--build", str(build_dir), "-j", str(jobs)])


def run_tests(args: list[str]) -> None:
    """Run tests with a TMPDIR of their own; a `litryn-*` directory, a browser's
    `com.google.Chrome.*` or a Firefox `tmp-*.xpi` they leave there fails the lane, named
    (tests/temporary_directory.mjs removes each test's own and each browser's on every exit)."""
    # Under /tmp, short: a browser's socket path inside it must stay within the 107-byte limit.
    lane = Path(tempfile.mkdtemp(prefix="lt-", dir="/tmp"))
    previous = os.environ.get("TMPDIR")
    os.environ["TMPDIR"] = str(lane)
    try:
        run(args)
    finally:
        if previous is None:
            del os.environ["TMPDIR"]
        else:
            os.environ["TMPDIR"] = previous
        left = sorted(
            p.name
            for p in lane.iterdir()
            if p.name.startswith(("litryn-", "com.google.Chrome."))
            or (p.name.startswith("tmp-") and p.name.endswith(".xpi"))
        )
        shutil.rmtree(lane, ignore_errors=True)
    if left:
        raise SystemExit(f"tests left temporary directories: {', '.join(left)}")


def test(build_dir: Path, profile: str, jobs: int, *, wasm: dict | None = None) -> None:
    args = [
        require("ctest"),
        "--test-dir",
        str(build_dir),
        "-j",
        str(jobs),
        "--output-on-failure",
        "--no-tests=error",
    ]
    label = PROFILE_LABELS[profile]
    if label is not None:
        args.extend(["-L", label])
    # The CI mirror leaves the release_only tests to the full matrix (VALIDATION "CI mirror").
    if os.environ.get("LITRYN_CI_EXCLUDE"):
        args.extend(["-LE", os.environ["LITRYN_CI_EXCLUDE"]])
    if wasm is not None:
        args.append("--verbose")  # Retain the actual emulator command for every test.
    inventory = subprocess.run(
        args + ["--show-only=json-v1"], check=True, text=True, stdout=subprocess.PIPE
    )
    count = len(json.loads(inventory.stdout)["tests"])
    if not count:
        raise SystemExit(f"empty CTest selection: {profile} in {build_dir}")
    if wasm is not None:
        wasm_inventory(build_dir, json.loads(inventory.stdout), wasm)
    if EVIDENCE is not None:
        EVIDENCE.selection(build_dir, profile, count)
    run_tests(args)


def wasm_record(build_dir: Path, name: str, value: dict) -> None:
    path = build_dir / name
    path.write_text(json.dumps(value, indent=2) + "\n")
    if EVIDENCE is not None:
        shutil.copyfile(path, EVIDENCE.directory / name)
        EVIDENCE.artifact(path)


def wasm_configuration(build_dir: Path, profile: str = "native") -> dict:
    """Check CMake's generated facts, not the name of a configure wrapper."""
    from prerequisites import probe

    cache = dict(
        re.findall(
            r"^([^/#\n][^:\n]*):[^=\n]+=(.*)$", (build_dir / "CMakeCache.txt").read_text(), re.M
        )
    )
    systems = list((build_dir / "CMakeFiles").glob("*/CMakeSystem.cmake"))
    if len(systems) != 1:
        raise SystemExit("expected one fresh CMake system definition")
    system = systems[0].read_text()
    compiler = (systems[0].parent / "CMakeCCompiler.cmake").read_text()
    match = re.search(r'set\(CMAKE_C_COMPILER "([^"]+)"\)', compiler)
    if (
        cache.get("EMSCRIPTEN") != "1"
        or 'set(CMAKE_SYSTEM_NAME "Emscripten")' not in system
        or 'set(CMAKE_CROSSCOMPILING "TRUE")' not in system
        or not match
        or Path(match[1]).resolve() != Path(require("emcc")).resolve()
        or cache.get("LITRYN_PROFILE") != profile
        or cache.get("LITRYN_BUILD_TESTS") != "ON"
    ):
        raise SystemExit("portable suite requires Emscripten and the selected test-enabled profile")
    emulator = cache.get("CMAKE_CROSSCOMPILING_EMULATOR", "").split(";")
    if not emulator[0] or not Path(emulator[0]).is_file():
        raise SystemExit("missing configured Wasm emulator")
    runtime = probe([*emulator, "--version"])
    sdk = probe([match[1], "--version"])
    if (
        runtime["status"] != "available"
        or not re.fullmatch(r"v\d+\.\d+\.\d+", runtime["output"])
        or sdk["status"] != "available"
        or "Emscripten" not in sdk["output"]
    ):
        raise SystemExit("unverified Emscripten compiler or configured Node runtime")
    result = {
        "system": "Emscripten",
        "crossCompiling": True,
        "profile": cache["LITRYN_PROFILE"],
        "buildType": cache["CMAKE_BUILD_TYPE"],
        "toolchain": cache["CMAKE_TOOLCHAIN_FILE"],
        "compiler": match[1],
        "compilerVersion": sdk["output"],
        "emulator": emulator,
        "runtimeVersion": runtime["output"],
    }
    wasm_record(build_dir, "wasm-toolchain.json", result)
    print(json.dumps(result), flush=True)
    return result


def wasm_inventory(build_dir: Path, inventory: dict, configuration: dict) -> None:
    wasm_record(build_dir, "wasm-inventory.json", inventory)
    emulator = configuration["emulator"]
    artifacts = {}
    for selected in inventory["tests"]:
        command = selected.get("command", [])
        if (
            command[: len(emulator)] != emulator
            or len(command) <= len(emulator)
            or any(p["name"] == "DISABLED" and p["value"] for p in selected.get("properties", []))
        ):
            raise SystemExit(
                f"test does not execute through configured emulator: {selected['name']}"
            )
        script = Path(command[len(emulator)])
        binary = script.with_suffix(".wasm")
        if script.suffix != ".js" or not script.is_file() or not binary.is_file():
            raise SystemExit(f"missing compiled Wasm test: {selected['name']}")
        with binary.open("rb") as stream:
            if stream.read(8) != b"\0asm\x01\0\0\0":
                raise SystemExit(f"not a Wasm module: {binary}")
        for path in (script, binary):
            artifacts[str(path)] = hashlib.sha256(path.read_bytes()).hexdigest()
    wasm_record(build_dir, "wasm-test-artifacts.json", artifacts)


def portable_wasm(build_root: Path, jobs: int) -> None:
    from prerequisites import collect

    selection = argparse.Namespace(
        selection="wasm", lane=None, compiler=None, suite=None, browser=None, provider=None
    )
    report = collect(ROOT, selection)
    print(json.dumps(report), flush=True)
    if report["exitCode"]:
        raise SystemExit("portable Wasm prerequisites unmet")
    build_dir = build_root / "wasm"
    if (build_dir / "CMakeCache.txt").exists():
        raise SystemExit("portable Wasm validation requires a fresh build directory")
    run(
        [
            require("emcmake"),
            require("cmake"),
            "-S",
            str(ROOT),
            "-B",
            str(build_dir),
            "-DLITRYN_PROFILE=native",
        ]
    )
    configuration = wasm_configuration(build_dir)
    build(build_dir, jobs)
    test(build_dir, "all", jobs, wasm=configuration)


def native(build_root: Path, jobs: int, lane: str | None = None) -> None:
    module_check()
    specs = [
        ("gcc-debug", "gcc", "Debug", validation_options()),
        (
            "gcc-release",
            "gcc",
            "Release",
            validation_options(
                benchmarks=True,
                parse_dump=True,
                unicode_probe=True,
            ),
        ),
        (
            "clang-release",
            "clang",
            "Release",
            validation_options(
                benchmarks=True,
                parse_dump=True,
                unicode_probe=True,
            ),
        ),
    ]
    for name, compiler, build_type, extra in specs:
        if lane is not None and name != lane:
            continue
        build_dir = build_root / name
        configure(build_dir, compiler=compiler, build_type=build_type, extra=extra)
        build(build_dir, jobs)
        test(build_dir, "all", jobs)
        header_check(compiler, build_root)


def publication_options() -> list[str]:
    return ["-DLITRYN_PROFILE=editor", "-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE"]


def editor_app(build_root: Path, jobs: int, suite: str, browser: str) -> None:
    """Build a matching isolated app/worker/reader and reuse application acceptance."""
    module_check()
    inspection = build_root / "inspection"
    worker_build = build_root / "editor-native"
    app = build_root / "editor-app"
    run(
        [
            require("emcmake"),
            require("cmake"),
            "-S",
            str(ROOT / "wasm/inspection"),
            "-B",
            str(inspection),
            "-DCMAKE_BUILD_TYPE=Release",
        ]
    )
    build(inspection, jobs)
    configure(
        worker_build,
        compiler="gcc",
        build_type="Release",
        extra=publication_options() + [f"-DLITRYN_INSPECTION_ASSETS={inspection}"],
    )
    run(
        [
            require("cmake"),
            "--build",
            str(worker_build),
            "-j",
            str(jobs),
            "--target",
            "litryn_editor_worker",
            "litryn_native_paint_tests",
            "litryn_reader_tests",
            "litryn",
        ]
    )
    # The compiled reader against the native one, which only a tree with its assets registers.
    run_tests(
        [
            require("ctest"),
            "--test-dir",
            str(worker_build),
            "-L",
            "^reader$",
            "--output-on-failure",
            "--no-tests=error",
        ]
    )
    worker = worker_build / "litryn_editor_worker"
    run(
        [
            sys.executable,
            "-B",
            "tests/native_proof.py",
            str(worker_build / "litryn_native_paint_tests"),
        ]
    )
    run([require("node"), "apps/editor/build.mjs", str(app), str(worker), str(inspection)])
    # Explicit product controls; no ambient experiment may silently change this gate.
    os.environ.update(
        LITRYN_EDITOR_ASSETS=str(app),
        LITRYN_INSPECTION_ASSETS=str(inspection),
        LITRYN_PUBLICATION_UPDATE="sections",
        LITRYN_NATIVE_PLAN_REUSE="on",
        LITRYN_OPTIMIZER_PROFILE="0",
        LITRYN_TEST_BUILD_ROOT=str(build_root / "test-assets"),
    )
    if EVIDENCE is not None:
        EVIDENCE.artifact(app / "manifest.json")
        EVIDENCE.artifact(worker)
    # A worker with no Liang provider refuses automatic hyphenation visibly.
    no_liang = build_root / "editor-no-liang"
    configure(
        no_liang,
        compiler="gcc",
        build_type="Release",
        extra=publication_options()
        + [f"-DLITRYN_INSPECTION_ASSETS={inspection}", "-DLITRYN_BUILD_HYPHENATION_LIANG=OFF"],
    )
    run(
        [
            require("cmake"),
            "--build",
            str(no_liang),
            "-j",
            str(jobs),
            "--target",
            "litryn_editor_worker",
        ]
    )
    run_tests(
        [
            require("node"),
            "tests/editor_provider_availability.mjs",
            str(no_liang / "litryn_editor_worker"),
        ]
    )
    run_tests(
        [
            require("node"),
            "tests/editor_acceptance.mjs",
            f"--worker={worker}",
            f"--suite={suite}",
            f"--browser={browser}",
        ]
    )


def journey_runs(lane: str, browser: str, worker: Path, output: Path) -> list[dict]:
    """The lane's runs in one browser from the one journey list (tests/journeys.json), each with
    its arguments; the assets come from the LITRYN_*_ASSETS the journeys read."""
    listing = subprocess.run(
        [
            require("node"),
            "tests/journeys.mjs",
            "runs",
            "--lane",
            lane,
            "--browser",
            browser,
            "--json",
            "--worker",
            str(worker),
            "--output-dir",
            str(output),
        ],
        check=True,
        text=True,
        stdout=subprocess.PIPE,
        cwd=ROOT,
    )
    return json.loads(listing.stdout)


def journey_list_check() -> None:
    """Every journey file is in the one journey list, the list is well formed, and every page
    wait names its publication."""
    run([require("node"), "tests/journeys.mjs", "check"])


def editor_browser(build_root: Path, jobs: int, browser: str) -> None:
    """The production editor with a local C/Lua 5.1 engine, using existing drivers."""
    module_check()
    inspection = build_root / "inspection"
    engine = build_root / "browser-engine"
    app = build_root / "browser-app"
    run(
        [
            require("emcmake"),
            require("cmake"),
            "-S",
            str(ROOT / "wasm/inspection"),
            "-B",
            str(inspection),
            "-DCMAKE_BUILD_TYPE=Release",
        ]
    )
    build(inspection, jobs)
    run(
        [
            require("emcmake"),
            require("cmake"),
            "-S",
            str(ROOT),
            "-B",
            str(engine),
            "-DCMAKE_BUILD_TYPE=Release",
            "-DLITRYN_PROFILE=editor",
            "-DLITRYN_LUA_PROVIDER=lua51",
            "-DLITRYN_BUILD_TESTS=ON",
        ]
    )
    configuration = wasm_configuration(engine, "editor")
    build(engine, jobs)
    test(engine, "all", jobs, wasm=configuration)
    run(
        [
            require("node"),
            "apps/editor/build.mjs",
            str(app),
            str(engine / "litryn_editor_worker.mjs"),
            str(inspection),
            "--browser",
        ]
    )
    if EVIDENCE is not None:
        EVIDENCE.artifact(app / "manifest.json")
    run([require("npm"), "--prefix", "apps/editor", "run", "check"])
    run([require("npm"), "--prefix", "apps/editor", "run", "format:check"])
    run([sys.executable, "tools/editor_protocol.py", "--check"])
    run([sys.executable, "tools/catalogue.py", "--check"])
    for name in (
        "editor_browser_diagnostics_test",
        "editor_wire",
        "editor_transport",
        "editor_form_drafts",
        "editor_architecture",
        "editor_units",
        "editor_assembly",
        "editor_recovery_store",
        "editor_adoption",
        "editor_source_queue",
        "editor_publication",
        "editor_sections",
        "editor_process_memory_checks",
    ):
        run_tests([require("node"), f"tests/{name}.mjs"])
    # A separate native owner supplies the independent resolved-project facts
    # oracle for the minimal SDK browser host. Never attach to an editor session.
    native = build_root / "sdk-native"
    native_app = build_root / "sdk-native-app"
    configure(
        native,
        compiler="gcc",
        build_type="Release",
        extra=publication_options() + [f"-DLITRYN_INSPECTION_ASSETS={inspection}"],
    )
    run(
        [
            require("cmake"),
            "--build",
            str(native),
            "-j",
            str(jobs),
            "--target",
            "litryn_editor_worker",
            "litryn",
        ]
    )
    native_worker = native / "litryn_editor_worker"
    # The browser engine publishes every bundled example as the native worker does.
    run(
        [
            require("node"),
            "tests/browser_engine_examples.mjs",
            str(native_worker),
            str(engine / "litryn_editor_worker.mjs"),
        ]
    )
    run(
        [
            require("node"),
            "apps/editor/build.mjs",
            str(native_app),
            str(native_worker),
            str(inspection),
        ]
    )
    # The browser-engine lane of the journey list: every journey's browser-owned route, and the
    # journeys that need the browser app (capacity on both routes, the SDK hosts).
    os.environ.update(
        LITRYN_EDITOR_ASSETS=str(native_app),
        LITRYN_INSPECTION_ASSETS=str(inspection),
        LITRYN_BROWSER_ASSETS=str(app),
    )
    run_tests(
        [
            require("node"),
            "tests/acceptance_documents.mjs",
            str(native_worker),
            str(native / "litryn"),
        ]
    )
    # A fresh folder for the runs' records: the capacity runner refuses to overwrite one.
    output = Path(tempfile.mkdtemp(prefix="journeys-", dir=build_root))
    for selected in ["google-chrome", "firefox"] if browser == "both" else [browser]:
        for journey in journey_runs("browser-engine", selected, native_worker, output):
            run_tests([require("node"), f"tests/{journey['name']}.mjs", *journey["argv"]])


# Tests the sanitizer lane must hold: an inventory without one refuses the lane.
SANITIZED_TESTS = ("litryn.image_fuzz", "litryn.raster_png")


def sanitizer(build_root: Path, jobs: int) -> None:
    build_dir = build_root / "sanitize"
    configure(build_dir, compiler="clang", build_type="Debug", extra=["-DLITRYN_PROFILE=sanitizer"])
    build(build_dir, jobs)
    inventory = subprocess.run(
        [require("ctest"), "--test-dir", str(build_dir), "--show-only=json-v1"],
        check=True,
        text=True,
        stdout=subprocess.PIPE,
    )
    names = {t["name"] for t in json.loads(inventory.stdout)["tests"]}
    missing = [name for name in SANITIZED_TESTS if name not in names]
    if missing:
        raise SystemExit(f"the sanitizer lane lacks {', '.join(missing)}")
    os.environ.update(ASAN_OPTIONS="detect_leaks=1", UBSAN_OPTIONS="halt_on_error=1")
    test(build_dir, "all", jobs)


def luajit_native(build_root: Path, jobs: int) -> None:
    module_check()
    for name, compiler, build_type in [
        ("gcc-debug", "gcc", "Debug"),
        ("gcc-release", "gcc", "Release"),
        ("clang-release", "clang", "Release"),
    ]:
        build_dir = build_root / f"luajit-{name}"
        configure(
            build_dir,
            compiler=compiler,
            build_type=build_type,
            extra=validation_options() + ["-DLITRYN_BUILD_LUAJIT=ON"],
        )
        build(build_dir, jobs)
        test(build_dir, "luajit", jobs)


def changed(base: str | None) -> None:
    require("git")
    diff_range = [] if base is None else [f"{base}...HEAD"]
    run(["git", "diff", "--check", *diff_range])
    if base is None:
        return
    names = subprocess.run(
        ["git", "diff", "--name-only", f"{base}...HEAD"],
        cwd=ROOT,
        check=True,
        text=True,
        stdout=subprocess.PIPE,
    ).stdout.splitlines()
    for name in names:
        path = ROOT / name
        if not path.is_file():
            continue
        if path.suffix == ".py":
            run([sys.executable, "-m", "py_compile", str(path)])
        elif path.suffix in {".js", ".mjs"}:
            run([require("node"), "--check", str(path)])


# Generated sources keep their generator's layout and are compared byte-for-byte.
FORMAT_GENERATED = {
    "tests/hyphenation_liang_cases.h",
    "tests/line_dictionary_cases.h",
    "src/hyphenation_liang_languages.h",
    "app/font_catalogue_faces.h",
    "apps/editor/host/protocol_constants.mjs",
    "apps/editor/host/protocol_constants.d.mts",
    "src/problem_text.c",
    "src/problem_text.h",
    "cli/starter_catalogue.h",
    "src/date_names.c",
}


def clang_tidy() -> str | None:
    """LITRYN_CLANG_TIDY, else the newest clang-tidy of major 22 or later on PATH, as
    tools/run-clang-tidy.sh finds it; None without one."""
    named = os.environ.get("LITRYN_CLANG_TIDY")
    names = [named] if named else [f"clang-tidy-{m}" for m in range(30, 21, -1)] + ["clang-tidy"]
    for name in names:
        path = shutil.which(name)
        if path is None:
            continue
        version = subprocess.run(
            [path, "--version"], check=False, text=True, stdout=subprocess.PIPE
        ).stdout
        major = re.search(r"LLVM version (\d+)\.", version)
        if major and int(major.group(1)) >= 22:
            return path
    return None


def memory_compare_check(build_root: Path, jobs: int) -> None:
    """No record compared as bytes where padding or a floating-point field lets equal values
    differ: clang-tidy's bugprone-suspicious-memory-comparison over every production translation
    unit of src and app the build compiles. A missing clang-tidy is UNRUN, never a pass."""
    tidy = clang_tidy()
    if tidy is None:
        print("UNRUN memory-compare check: install clang-tidy 22 or later", flush=True)
        return
    tree = every_unit_tree(build_root, jobs)
    compiled = {
        Path(entry["file"]).resolve()
        for entry in json.loads((tree / "compile_commands.json").read_text())
    }
    units = [
        path
        for path in sorted([*ROOT.glob("src/*.c"), *ROOT.glob("app/*.c")])
        if path.resolve() in compiled
    ]
    command = [
        tidy,
        "--quiet",
        "-p",
        str(tree),
        "-checks=-*,bugprone-suspicious-memory-comparison",
        "-warnings-as-errors=*",
        # A GCC database names warnings clang does not know.
        "-extra-arg=-Wno-unknown-warning-option",
        "-extra-arg=-Wno-error",
    ]

    def check(path: Path) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [*command, str(path)],
            check=False,
            cwd=ROOT,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )

    with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        results = list(pool.map(check, units))
    failed = [(path, r) for path, r in zip(units, results) if r.returncode != 0]
    for path, r in failed:
        print(r.stdout, end="", flush=True)
    if failed:
        raise SystemExit(f"memory-compare: {len(failed)} of {len(units)} translation units fail")
    print(f"PASS: no suspicious memory comparison in {len(units)} src and app translation units")


def format_check() -> None:
    """Check C/H with clang-format, JS/TS with the pinned Prettier and Python with ruff.

    A missing formatter is reported as UNRUN; it never counts as a pass."""
    require("git")
    tracked = subprocess.run(
        ["git", "ls-files", "*.c", "*.h", "*.py"],
        cwd=ROOT,
        check=True,
        text=True,
        stdout=subprocess.PIPE,
    ).stdout.splitlines()
    tracked = [
        n for n in tracked if not n.startswith("dependencies/") and n not in FORMAT_GENERATED
    ]
    unrun = []
    run(
        [
            require("clang-format"),
            "--dry-run",
            "-Werror",
            *[n for n in tracked if n.endswith((".c", ".h"))],
        ]
    )
    prettier = ROOT / "apps/editor/node_modules/.bin/prettier"
    if prettier.exists():
        run([require("npm"), "--prefix", "apps/editor", "run", "format:check"])
    else:
        unrun.append("JavaScript/TypeScript: install apps/editor dependencies for Prettier")
    ruff = os.environ.get("LITRYN_RUFF") or shutil.which("ruff")
    if ruff:
        run([ruff, "format", "--check", *[n for n in tracked if n.endswith(".py")]])
    else:
        unrun.append("Python: put ruff on PATH or set LITRYN_RUFF")
    for reason in unrun:
        print(f"UNRUN format check: {reason}", flush=True)


GLYPH_INPUTS = {"glyph_inputs.c", "glyph_inputs.h"}
GLYPH_ORDER = {"glyph_order.c", "glyph_order.h"}
GLYPH_ORIGINS = {"glyph_origins.c", "glyph_origins.h"}
RUN_RECORDS = {"run_record.c", "run_record.h", "run_rules.c"}
PAGINATION_SOURCES = {
    "pagination.c",
    "pagination_flow.c",
}

DISPLAY_CONSUMERS = {
    "composition_policy.c",
    "composition_policy.h",
    "native_edit_bounds.c",
    "native_edit_regions.c",
    "native_edit_regions.h",
    "cluster_parts.c",
    "cluster_parts.h",
    "native_edit_capture.c",
    "native_edit_capture.h",
    "native_edit_sources.c",
    "native_edit_sources.h",
    "item_moves.c",
    "item_moves.h",
    "page_moves.c",
    "page_moves.h",
    "native_gap.c",
    "native_gap.h",
    "text_display.c",
    "text_display.h",
    "text_display_internal.h",
    "text_display_pages.c",
    "text_layout.c",
    "text_layout_diagnostics.c",
    "text_layout_faces.c",
    "text_layout_features.c",
    "text_layout_notes.c",
    "text_layout_display.c",
    "text_layout_flow.c",
    "text_frame_setup.c",
    "text_frame_columns.c",
    "text_frame_objects.c",
    "text_frame_rooms.c",
    "text_object_place.c",
    "text_object_place.h",
    "text_paragraph_setup.c",
    "text_layout_internal.h",
    "text_layout.h",
    "text_decorations.c",
    "text_decorations.h",
    "render_frame.c",
    "render_frame.h",
    "font_opentype.c",
    "font_opentype.h",
    "font_opentype_internal.h",
    "text_svg.c",
    "text_svg.h",
    "text_svg_internal.h",
    "text_svg_pdf.c",
    "text_svg_pdf_fonts.c",
    "text_svg_pdf_order.c",
    "text_svg_lines.c",
    "text_svg_publication.c",
    "text_svg_web_fonts.c",
    "text_svg_web_fonts.h",
    "compile_command.c",
    # A project's font file is judged by the reader that sets it.
    "project_files.c",
    # The language server evaluates a text in the families a publication sets it in, and offers
    # them with the release's others.
    "language_project.c",
    "language_offers.c",
    "publication_compile.c",
    "publication_compile.h",
    "composed_problems.c",
    "composed_problems.h",
    "font_outline.c",
    "font_outline.h",
    "inspection_capture.c",
    "inspection_capture.h",
    "inspection_capture_internal.h",
    "inspection_segments.c",
    "native_presentation.c",
    "native_figures.c",
    "native_relocation.c",
    "native_layout_inputs.c",
    "native_layout_inputs.h",
    "native_presentation.h",
    "native_semantics.c",
    "native_semantics.h",
    "native_page_targets.c",
    "native_page_targets.h",
    "native_table_grid.c",
    "native_table_grid.h",
    "native_tables.c",
    "native_scene.c",
    "native_scene.h",
    "native_scene_internal.h",
    "native_scene_drawing.c",
    "native_scene_tree.c",
    "native_scene_spreads.c",
    "native_scene_effects.c",
    "native_scene_build.c",
    "native_scene_output.c",
    "native_scene_structure.c",
    "native_scene_structure.h",
    "native_scene_html.c",
    "native_scene_html.h",
    "native_scene_fonts.c",
    "native_scene_fonts.h",
    "native_scene_facts.c",
    "native_publication.c",
    "native_publication.h",
    "native_publication_internal.h",
    "native_publication_key.h",
    "native_publication_keys.c",
    "native_publication_geometry.c",
    "native_publication_counts.c",
    "native_publication_flow.c",
    "native_publication_marks.c",
    "native_publication_output.c",
    "native_pages.c",
    "native_pages.h",
    "page_packet.c",
    "page_packet.h",
    "page_paint.c",
    "page_paint.h",
    "native_copies.c",
    "native_story_store.c",
    "native_policy.c",
    "native_policy.h",
    "font_catalogue.c",
    "font_catalogue.h",
    "font_catalogue_faces.h",
    "live_session.c",
    "live_session_book.c",
    "live_session_breaks.c",
    "live_session_breaks.h",
    "live_session_calls.c",
    "live_session_composed.c",
    "live_session_format.c",
    "live_session_images.c",
    "live_session_insert.c",
    "live_session_links.c",
    "live_session_local.c",
    "live_session_objects.c",
    "live_session_opened.c",
    "live_session_opened.h",
    "live_session_paragraphs.c",
    "live_session_paste.c",
    "live_session_results.c",
    "live_session_reveal.c",
    "live_session_inputs.c",
    "live_session_joins.c",
    "live_session_keys.c",
    "live_session_landing.c",
    "live_session_selection.c",
    "live_session_snapshot.c",
    "live_session_space.c",
    "live_session_tables.c",
    "live_session_text_formats.c",
    "live_session_text_formats.h",
    "live_session_text_shown.c",
    "live_session_text_values.c",
    "live_session_typed_formats.c",
    "live_session_typed_formats.h",
    "live_session_typing.c",
    "live_session_internal.h",
    "source_trial.c",
    "source_trial.h",
    "editor_worker.c",
    "forward_targets.c",
    "forward_gaps.c",
    "forward_paragraph.c",
    "forward_rows.c",
    "forward_rows.h",
    "forward_scope.c",
    "forward_target_internal.h",
    "forward_target_plan.c",
    "forward_targets.h",
}


def alignment_check() -> None:
    """Ask allocators only for alignments every target admits.

    An allocator admits no alignment past max_align_t's, which is 8 on wasm32 and Apple arm64
    and 16 with glibc, so a literal alignment above 8 passes on Linux and is refused there. An
    alignment is the _Alignof of what is stored, or max_align_t's for any object: never a number
    above 8, written in a call or in a macro the call names.
    """
    calls = {"litryn_allocate": 2, "litryn_deallocate": 3, "litryn_vector_init": 3}
    literal = re.compile(r"\(?\s*(\d+)\s*[uU]?\s*\)?$")
    problems = []
    for path in sorted(
        [*ROOT.glob("src/*.[ch]"), *ROOT.glob("app/*.[ch]"), *ROOT.glob("tests/*.[ch]")]
    ):
        text = path.read_text(errors="replace")
        macros = {}
        for m in re.finditer(r"^#define\s+(\w+)\s+(.+)$", text, re.M):
            v = literal.match(m.group(2).strip())
            if v:
                macros[m.group(1)] = int(v.group(1))
        for name, index in calls.items():
            for m in re.finditer(r"\b" + name + r"\s*\(", text):
                depth, arg, args, i = 1, "", [], m.end()
                while i < len(text) and depth:
                    c = text[i]
                    depth += c in "([{"
                    depth -= c in ")]}"
                    if depth == 1 and c == ",":
                        args.append(arg)
                        arg = ""
                    elif depth:
                        arg += c
                    i += 1
                args.append(arg)
                if len(args) <= index:
                    continue
                a = args[index].strip()
                v = literal.match(a)
                value = int(v.group(1)) if v else macros.get(a)
                if value is not None and value > 8:
                    line = text.count("\n", 0, m.start()) + 1
                    problems.append(f"{path.relative_to(ROOT)}:{line}: alignment {a} above 8")
    if problems:
        raise SystemExit("\n".join(problems))


def module_check() -> None:
    """Keep include dependencies acyclic and the narrow read interfaces narrow."""
    alignment_check()
    # Test fixtures, and the release's default family and maths face beside its catalogue.
    release_faces = [ROOT / "dependencies/fonts/tinos", ROOT / "dependencies/fonts/stix-two-math"]
    for fonts in [*(ROOT / "tests/fonts").iterdir(), *release_faces]:
        font_manifest = json.loads((fonts / "manifest.json").read_text())
        expected_fonts = set(font_manifest["sha256"]) | {"manifest.json", "README.md"}
        actual_fonts = {p.name for p in fonts.iterdir() if p.is_file()}
        if actual_fonts != expected_fonts:
            raise SystemExit(f"unexpected font fixture inventory: {fonts.name}")
        for name, digest in font_manifest["sha256"].items():
            if hashlib.sha256((fonts / name).read_bytes()).hexdigest() != digest:
                raise SystemExit(f"modified pinned font fixture: {name}")
    # The generated CMYK and sRGB profiles are their generator's output, byte for byte.
    run([sys.executable, str(ROOT / "tools/icc_profiles.py"), "--check"])
    portable = ROOT / "dependencies/lua-5.1.5"
    portable_manifest = json.loads((portable / "LITRYN_MANIFEST.json").read_text())
    if (
        portable_manifest["version"] != "5.1.5"
        or portable_manifest["archiveSha256"]
        != "2640fc56a795f29d28ef15e13c34a47e223960b0240e8cb0a82d9b0738695333"
    ):
        raise SystemExit("unexpected portable Lua pin")
    retained = {p.relative_to(portable).as_posix() for p in portable.rglob("*") if p.is_file()}
    if retained != set(portable_manifest["files"]) | {"LITRYN_MANIFEST.json", "LITRYN.md"}:
        raise SystemExit("unexpected portable Lua retained inventory")
    for name, record in portable_manifest["files"].items():
        if hashlib.sha256((portable / name).read_bytes()).hexdigest() != record["sha256"]:
            raise SystemExit(f"modified portable Lua upstream source: {name}")
    runtime = ROOT / "dependencies/luajit"
    manifest = json.loads((runtime / "LITRYN_MANIFEST.json").read_text())
    if manifest["commit"] != "c6ffc141a8762b41703f9287d63d93622a13dd8f":
        raise SystemExit("unexpected LuaJIT pin")
    retained = {p.relative_to(runtime).as_posix() for p in runtime.rglob("*") if p.is_file()}
    expected = set(manifest["files"]) | {"LITRYN_MANIFEST.json", "LITRYN.md"}
    if retained != expected:
        raise SystemExit(f"unexpected LuaJIT retained inventory: {retained ^ expected}")
    for name, record in manifest["files"].items():
        if hashlib.sha256((runtime / name).read_bytes()).hexdigest() != record["sha256"]:
            raise SystemExit(f"modified LuaJIT upstream source: {name}")
    for path in [
        *(ROOT / "src").glob("*.[ch]"),
        *(ROOT / "app").glob("*.[ch]"),
        *(ROOT / "cli").glob("*.[ch]"),
        *(ROOT / "include/litryn").glob("*.h"),
    ]:
        includes = re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', path.read_text(), re.M)
        if path.name != "luajit.c" and any(
            name in {"lua.h", "luajit.h", "lualib.h", "lauxlib.h"} or name.startswith("lj_")
            for name in includes
        ):
            raise SystemExit(f"Lua execution dependency outside optional adapter: {path}")
        if "lua_runtime.h" in includes and path.name not in {"luajit.c", "document_evaluate.h"}:
            raise SystemExit(f"Runtime dependency outside explicit optional services: {path}")
    paths = sorted(
        [
            *(ROOT / "include/litryn").glob("*.h"),
            *(ROOT / "src").glob("*.h"),
            *(ROOT / "app").glob("*.h"),
            *(ROOT / "cli").glob("*.h"),
        ]
    )
    known = {path.resolve() for path in paths}

    def dependencies(path: Path) -> set[Path]:
        found = set()
        for name in re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', path.read_text(), re.M):
            candidates = [
                path.parent / name,
                ROOT / "include" / name,
                ROOT / "src" / name,
                ROOT / "app" / name,
                ROOT / "cli" / name,
            ]
            for candidate in candidates:
                if candidate.resolve() in known:
                    found.add(candidate.resolve())
                    break
        return found

    graph = {path: dependencies(path) for path in known}

    def closure(path: Path, stack: tuple[Path, ...] = ()) -> set[Path]:
        if path in stack:
            chain = " -> ".join(str(p.relative_to(ROOT)) for p in (*stack, path))
            raise SystemExit(f"include cycle: {chain}")
        result = set(graph[path])
        for child in graph[path]:
            result.update(closure(child, (*stack, path)))
        return result

    reachable = {path: closure(path) for path in known}
    barriers = {
        "src/source_cursor.h": {"source_internal.h"},
        "src/source_metrics.h": {"source_internal.h"},
        "src/authored_selection.h": {"authored_edit.h"},
        "src/authored_plan.h": {"authored_edit.h", "authored_internal.h"},
        "src/authored_update.h": {"authored_internal.h", "syntax_internal.h"},
    }
    for name, forbidden in barriers.items():
        bad = {p.name for p in reachable[ROOT / name]} & forbidden
        if bad:
            raise SystemExit(f"{name} exposes forbidden implementation dependencies: {sorted(bad)}")
    for path in (ROOT / "include/litryn").glob("*.h"):
        bad = [p for p in reachable[path] if p.parent != ROOT / "include/litryn"]
        if bad:
            raise SystemExit(f"public header {path.name} depends on private headers: {bad}")
    run([sys.executable, str(ROOT / "tools/editor_protocol.py"), "--check"])
    run([sys.executable, str(ROOT / "tools/catalogue.py"), "--check"])
    # Private application services may format text but cannot perform process/OS I/O.
    for name in (
        "src/source_projection.c",
        "src/source_history.c",
        "app/editor_session.c",
        "app/editor_session_source.c",
        "app/editor_session_publishing.c",
        "app/editor_session_objects.c",
        "app/editor_session_styles.c",
        "app/editor_session_queries.c",
        "app/editor_session_library.c",
        "app/editor_session_language.c",
        "app/editor_request.c",
        "app/editor_response.c",
    ):
        body = (ROOT / name).read_text()
        if re.search(r'#include\s*[<"](?:sys/|unistd|windows|pthread|fcntl)', body) or re.search(
            r"\b(?:fopen|fread|fwrite|fflush|fork|execve|CreateFile|socket)\s*\(", body
        ):
            raise SystemExit(f"OS/process I/O in private application service: {name}")
    response_includes = re.findall(
        r'#include\s*[<"]([^">]+)', (ROOT / "app/editor_response.c").read_text()
    )
    # Fixed ID records use only C byte copying; no new engine or host dependency.
    if set(response_includes) != {"editor_response.h", "editor_protocol.h", "string.h"}:
        raise SystemExit("response writer crossed its private session/protocol boundary")
    # The optional Unicode adapter must never become a dependency of the core.
    cmake = "\n".join(
        (ROOT / "cmake" / name).read_text()
        for name in ("EngineTargets.cmake", "Providers.cmake", "Options.cmake")
    )
    match = re.search(r"add_library\(litryn_core STATIC(.*?)\)", cmake, re.S)
    if match is None:
        raise SystemExit("cannot locate litryn_core sources in cmake/EngineTargets.cmake")
    for name in re.findall(r"src/[\w]+\.c", match[1]):
        direct = dependencies(ROOT / name)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if any(
            p.name
            in {
                "text_seam.h",
                "lua_runtime.h",
                "paragraph_optimizer.h",
                "paragraph_starts.h",
                "note_areas.h",
                "typesetting.h",
                "typesetting_harfbuzz.h",
                "linebreak.h",
                "lineflow.h",
                "line_reconstruct.h",
                "line_discretionary.h",
                "typesetting_shape.h",
                "hyphenation.h",
                "justification.h",
                "line_compose.h",
                "lineflow_internal.h",
            }
            or p.parent in {ROOT / "app", ROOT / "cli"}
            for p in transitive
        ):
            raise SystemExit(f"core translation unit depends on editing/host interfaces: {name}")
    access = ROOT / "src/authored_table_access.h"
    for path in [
        *reachable,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if access in transitive and path.name not in {"authored.c", "authored_table.c"}:
            raise SystemExit(f"canonical table layout exposed outside storage: {path}")
    # Pure typed quantity evaluation is above immutable authored/source queries.
    # Frontend/lowering must not depend on runtime unit or arithmetic policy.
    quantity_header = ROOT / "src/quantity.h"
    quantity_source = ROOT / "src/quantity.c"
    allowed_quantity = {
        quantity_header,
        ROOT / "src/source_cursor.h",
        ROOT / "include/litryn/authored.h",
        ROOT / "include/litryn/vector.h",
    }
    if dependencies(quantity_source) - allowed_quantity:
        raise SystemExit("quantity evaluator acquired an upward/storage dependency")
    frontend = {
        "parser.c",
        "parser_cursor.c",
        "parser_restart.c",
        "lexer.c",
        "syntax.c",
        "syntax_evidence.c",
        "syntax_surroundings.c",
        "source.c",
        "source_text.c",
        "source_tree.c",
    }
    for path in (ROOT / "src").glob("*.c"):
        if path.name in frontend or path.name.startswith("authored"):
            text = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
            direct = dependencies(path)
            closure = direct | set().union(*(reachable[p] for p in direct))
            if quantity_header in closure or re.search(r"\blitryn_quantity_\w+\s*\(", text):
                raise SystemExit(
                    f"frontend/authored production depends on quantity runtime: {path}"
                )
    content_header = ROOT / "src/content_value.h"
    presentation_header = ROOT / "src/presentation_value.h"
    # Counter numbering, the `\space(kind)` names and the maths notation parser are leaves of
    # their own (no includes but the C library, the allocator and the public types), read by
    # Content construction to refuse a `numbering`, a space's kind or notation source would refuse.
    if dependencies(ROOT / "src/content_value.c") - {
        content_header,
        ROOT / "src/utf8.h",
        ROOT / "src/counter_format.h",
        ROOT / "src/space_kind.h",
        ROOT / "src/math_parse.h",
    }:
        raise SystemExit("Content construction acquired an upward/VM/storage dependency")
    if dependencies(content_header) - {quantity_header, presentation_header}:
        raise SystemExit("Content interface acquired an upward dependency")
    if dependencies(ROOT / "src/presentation_value.c") - {presentation_header, ROOT / "src/utf8.h"}:
        raise SystemExit("presentation value validation acquired an upward dependency")
    if dependencies(ROOT / "src/content_range.c") - {
        ROOT / "src/content_range.h",
        ROOT / "src/text_flow.h",
        ROOT / "src/typography_build.h",
    }:
        raise SystemExit("Content range placement acquired an upward dependency")
    calls_header = ROOT / "src/content_calls.h"
    if dependencies(calls_header) != {
        ROOT / "src/command_binding.h",
        ROOT / "src/text_sequence.h",
    }:
        raise SystemExit("a text's calls acquired an upward dependency")
    if dependencies(ROOT / "src/content_calls.c") != {calls_header}:
        raise SystemExit("a text's calls read more than its chunks and what they read")
    if dependencies(ROOT / "src/content_occurrences.h") != {
        calls_header,
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("a text's occurrences acquired an upward dependency")
    if dependencies(ROOT / "src/content_occurrences.c") != {ROOT / "src/content_occurrences.h"}:
        raise SystemExit("a text's occurrences read more than its chunks")
    if dependencies(ROOT / "src/content_storage.h") != {ROOT / "src/content_realize.h"}:
        raise SystemExit("Content storage acquired a dependency")
    if dependencies(ROOT / "src/content_storage.c") != {ROOT / "src/content_storage.h"}:
        raise SystemExit("Content storage acquired a dependency")
    reads_header = ROOT / "src/content_reads.h"
    if dependencies(reads_header) != {
        ROOT / "src/label_digits.h",
        ROOT / "src/publishing.h",
        ROOT / "src/typography_build.h",
    } or dependencies(ROOT / "src/content_reads.c") != {
        reads_header,
        ROOT / "src/content_realize.h",
    }:
        raise SystemExit("what a text reads by name acquired an upward dependency")
    page_reads_header = ROOT / "src/content_page_reads.h"
    if dependencies(page_reads_header) != {
        reads_header,
        ROOT / "src/content_realize.h",
    } or dependencies(ROOT / "src/content_page_reads.c") != {page_reads_header}:
        raise SystemExit("what a text reads of pages acquired an upward dependency")
    if dependencies(ROOT / "src/content_realize.c") - {
        reads_header,
        page_reads_header,
        ROOT / "src/content_storage.h",
        ROOT / "src/content_range.h",
        ROOT / "src/content_realize.h",
        ROOT / "src/content_assembly.h",
        ROOT / "src/text_flow.h",
        ROOT / "src/typography_build.h",
        # Which child of a body starts at a byte, found by search and not by a walk, and the bytes
        # of a construct's own call.
        ROOT / "src/authored_reuse.h",
        # Which of its children a long paragraph is parted before, by their numbers: a core leaf.
        ROOT / "src/hash_slot.h",
    }:
        raise SystemExit("Content realization acquired an upward/VM dependency")
    if dependencies(ROOT / "src/content_assembly.c") - {
        ROOT / "src/content_assembly.h",
        # Which child of a body starts at a byte, found by search and not by a walk.
        ROOT / "src/authored_reuse.h",
        ROOT / "src/command_manifest.h",
        # The bodies that hold parts, where what stands between them is read as code.
        ROOT / "src/command_names.h",
        ROOT / "src/parser_cursor.h",
        # Which calls stand as their bytes, for what is in error in them.
        ROOT / "src/authored_value.h",
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("native assembly acquired an execution/storage dependency")
    if dependencies(ROOT / "src/command_manifest.c") - {
        ROOT / "src/command_manifest.h",
        ROOT / "src/authored_value.h",
        # A colour default, `(r:, g:, b:)`, is read by the leaf colour reader, with no names.
        ROOT / "src/color_value.h",
        ROOT / "src/command_names.h",
        # Where the search for a declared name begins: a leaf.
        ROOT / "src/hash_slot.h",
        # The one writer of JSON text: a leaf over the vector.
        ROOT / "src/json.h",
        ROOT / "src/presentation_value.h",
    }:
        raise SystemExit("command manifest acquired an execution dependency")
    if dependencies(ROOT / "src/command_value.c") - {ROOT / "src/command_value.h"}:
        raise SystemExit("native value functions acquired an execution dependency")
    if dependencies(ROOT / "src/command_value.h") - {ROOT / "src/command_manifest.h"}:
        raise SystemExit("native value functions acquired an execution dependency")
    typography_header = ROOT / "src/typography.h"
    allowed_typography = {
        ROOT / "src/authored_value.h",
        ROOT / "src/typography_build.h",
        typography_header,
        quantity_header,
        # Colour values: a leaf value reader over quantities, as quantity.h is over numbers.
        ROOT / "src/color_value.h",
        ROOT / "src/source_cursor.h",
        ROOT / "src/presentation_value.h",
        ROOT / "src/document_config.h",
        ROOT / "src/library.h",
        ROOT / "src/utf8.h",
        # SHA-256 of bytes, a leaf: a figure keeps its image's file as the digest of the path, as
        # exact as the path in a quarter of the bytes of every paragraph record.
        ROOT / "src/resource_digest.h",
        # The `\\space(kind)` scalars: a leaf table shared with the parser and lowering.
        ROOT / "src/space_kind.h",
        # Integer trigonometry, a leaf: a slant's exact tangent, resolved once with its angle.
        ROOT / "src/affine.h",
        # Dates, a leaf: \\today's text in its context's language.
        ROOT / "src/date_names.h",
        ROOT / "include/litryn/vector.h",
        # What a repeated text asks of its page, over the graph and the index the builder reads.
        ROOT / "src/page_answers.h",
        # The builder's parts share its private state and their calls into each other.
        ROOT / "src/typography_internal.h",
    }
    for path in [*(ROOT / "src").glob("typography*.c"), ROOT / "src/typography_internal.h"]:
        if dependencies(path) - allowed_typography:
            raise SystemExit(f"typography acquired an editing/host/storage dependency: {path}")
    for path in (ROOT / "src").glob("*.c"):
        if (
            path.name in frontend
            or path.name.startswith("authored")
            or path.name in {"quantity.c", "utf8.c"}
        ):
            direct = dependencies(path)
            closure = direct | set().union(*(reachable[p] for p in direct))
            text = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
            if typography_header in closure or re.search(r"\blitryn_typography_\w+\s*\(", text):
                raise SystemExit(f"lower layer depends on resolved typography: {path}")
    itemize_header = ROOT / "src/text_itemize.h"
    allowed_itemize = {
        ROOT / "src/text_flow.h",
        itemize_header,
        # Inline maths' breaks decide its item's bytes (one U+FFFC per piece): a core leaf.
        ROOT / "src/math_parse.h",
        ROOT / "src/source_cursor.h",
        # A generated `\space(kind)` (doc.space) names its scalar as source does: a core leaf.
        ROOT / "src/space_kind.h",
        # Its chunk set's table places locator tokens as every token-keyed table does: a core leaf.
        ROOT / "src/hash_slot.h",
        # Plain text is read eight bytes at a time: a core leaf.
        ROOT / "src/eight_bytes.h",
        # Where a chunk's records go in its one piece of memory: a core leaf.
        ROOT / "src/record_room.h",
        # The indentation a listing's lines share is read off its text as edits read it: a core leaf.
        ROOT / "src/listing_indent.h",
        # Whether a text has footnotes' marks so far, which the chunks tell: a core leaf.
        ROOT / "src/text_notes.h",
        # A paragraph is parted beside a space that is a grapheme of its own: a core leaf.
        ROOT / "src/unicode_word.h",
        ROOT / "src/utf8.h",
        ROOT / "include/litryn/vector.h",
    }
    if dependencies(itemize_header) - {typography_header, ROOT / "src/text_sequence.h"}:
        raise SystemExit("itemization interface acquired an upward dependency")
    chunk_header = ROOT / "src/text_chunk.h"
    paragraph_header = ROOT / "src/text_paragraph.h"
    if dependencies(paragraph_header) != {chunk_header, typography_header}:
        raise SystemExit("a text's paragraph record acquired an upward dependency")
    if dependencies(ROOT / "src/text_sequence.h") != {paragraph_header, ROOT / "src/edit_map.h"}:
        raise SystemExit("a text's chunk sequence acquired an upward dependency")
    label_digits = ROOT / "src/label_digits.h"
    if dependencies(label_digits) != {chunk_header, ROOT / "include/litryn/vector.h"}:
        raise SystemExit("which digits a number's text holds acquired an upward dependency")
    notes_header = ROOT / "src/text_notes.h"
    if dependencies(notes_header) != {ROOT / "src/blocks.h"} or dependencies(
        ROOT / "src/text_notes.c"
    ) != {notes_header}:
        raise SystemExit("a text's list of footnotes reads more than its own places")
    if dependencies(ROOT / "src/text_sequence.c") != {
        ROOT / "src/text_sequence.h",
        ROOT / "src/blocks.h",
        notes_header,
    }:
        raise SystemExit("a text's chunk sequence reads more than its chunks")
    if dependencies(ROOT / "src/text_itemize.c") - allowed_itemize:
        raise SystemExit("itemization acquired an editing/host/storage dependency")
    for path in (ROOT / "src").glob("*.c"):
        if path.name not in DISPLAY_CONSUMERS | {
            "paragraph_key.c",
            "paragraph_key.h",
            "evaluated_view.c",
            "evaluated_ranges.c",
            "document_preview.c",
            "content_realize.c",
            "content_reads.c",
            "content_page_reads.c",
            "content_storage.c",
            "content_calls.c",
            "content_occurrences.c",
            "content_range.c",
            "content_assembly.c",
            "document_evaluate.c",
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "hyphenation_liang.c",
            "hyphenation_liang.h",
            "hyphenation.c",
            "text_itemize.c",
            "text_sequence.c",
            "typesetting.c",
            "typesetting_harfbuzz.c",
            "linebreak.c",
            "lineflow.c",
            "line_reconstruct.c",
            "line_discretionary.c",
            "typesetting_shape.c",
            "typesetting_digits.c",
            "paragraph_results.c",
            "typesetting_rows.c",
            "typesetting_rows.h",
            "typesetting_window.c",
            "typesetting_window.h",
            "typesetting_run_text.c",
            "typesetting_run_text.h",
            "typesetting_marks.c",
            "typesetting_marks.h",
            "typesetting_origin.h",
            "typesetting_analysis.c",
            "typesetting_analysis.h",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "lineflow_internal.c",
        }:
            direct = dependencies(path)
            closure = direct | set().union(*(reachable[p] for p in direct))
            text = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
            if itemize_header in closure or re.search(r"\blitryn_text_itemiz\w*\s*\(", text):
                raise SystemExit(f"lower/editor layer depends on text itemization: {path}")
    # Its work counts what it did with its records as every stage does (stage_work.h).
    if dependencies(ROOT / "src/evaluated_view.h") - {
        ROOT / "src/content_realize.h",
        ROOT / "src/command_binding.h",
        ROOT / "src/stage_work.h",
    }:
        raise SystemExit("evaluated view acquired execution/editing authority")
    projection = ROOT / "src/evaluated_view.h"
    if dependencies(ROOT / "src/evaluated_ranges.c") != {
        projection,
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("evaluated ranges must read the projection alone")
    if dependencies(ROOT / "src/evaluated_view.c") - {
        projection,
        ROOT / "src/eight_bytes.h",
        ROOT / "src/utf8.h",
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("evaluated projection acquired source/runtime/host dependency")
    typesetting = ROOT / "src/typesetting.h"
    adapter = ROOT / "src/typesetting_harfbuzz.h"
    # Tab stops (LANGUAGE §4): shared stop lists a tab's run names by handle. Maths
    # (LANGUAGE §12): the provider-free layout an object's run is set by, its face a callback.
    # A patch states the runs of paragraphs it made again as an edit map states its runs. Its work
    # counts what it did with its records as every stage does (stage_work.h). A reader finds its
    # records by the sums of the shared sequence that holds its rows (blocks.h).
    origin = ROOT / "src/typesetting_origin.h"
    if dependencies(origin) != {ROOT / "include/litryn/types.h"}:
        raise SystemExit("shaping record identities depend on more than value types")
    if dependencies(typesetting) != {
        itemize_header,
        origin,
        ROOT / "src/record_ids.h",
        ROOT / "src/blocks.h",
        ROOT / "src/tab_table.h",
        ROOT / "src/math_layout.h",
        ROOT / "src/edit_map.h",
        ROOT / "src/paragraph_results.h",
        ROOT / "src/stage_work.h",
    } or dependencies(adapter) != {typesetting}:
        raise SystemExit("typesetting interfaces acquired backend/upward dependencies")
    allowed = {
        typesetting,
        ROOT / "src/typesetting_analysis.h",
        ROOT / "src/typesetting_digits.h",
        ROOT / "src/typesetting_marks.h",
        ROOT / "src/typesetting_rows.h",
        ROOT / "src/typesetting_run_text.h",
        ROOT / "src/typesetting_shape.h",
        ROOT / "src/typesetting_window.h",
        ROOT / "src/utf8.h",
        ROOT / "include/litryn/vector.h",
    }
    marks = ROOT / "src/typesetting_marks.h"
    if dependencies(marks) != {
        origin,
        ROOT / "src/blocks.h",
        ROOT / "src/edit_map.h",
        itemize_header,
    } or dependencies(ROOT / "src/typesetting_marks.c") != {marks}:
        raise SystemExit("signature ranges acquired unrelated authority")
    # The one reader of SheenBidi here: levels and scripts of a paragraph's text.
    analysis = ROOT / "src/typesetting_analysis.h"
    if dependencies(analysis) != {typesetting, ROOT / "include/litryn/vector.h"} or dependencies(
        ROOT / "src/typesetting_analysis.c"
    ) != {analysis, ROOT / "src/utf8.h"}:
        raise SystemExit("text analysis acquired unrelated authority")
    if dependencies(ROOT / "src/typesetting.c") - allowed:
        raise SystemExit("generic typesetting acquired non-core dependencies")
    # `kerning: optical` (TEXT_COMPOSITION "Optical kerning"): the adapter reads outlines into the
    # provider-free integer profiles, which depend on the allocator alone.
    optical = ROOT / "src/optical_kerning.h"
    if dependencies(optical) - {
        ROOT / "include/litryn/allocator.h",
        ROOT / "include/litryn/types.h",
    }:
        raise SystemExit("optical kerning acquired dependencies beyond the allocator")
    if dependencies(ROOT / "src/typesetting_harfbuzz.c") - {
        adapter,
        optical,
        ROOT / "src/utf8.h",
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("HarfBuzz adapter acquired unrelated dependencies")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if {typesetting, adapter} & transitive and path.name not in DISPLAY_CONSUMERS | {
            "paragraph_key.c",
            "paragraph_key.h",
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "hyphenation_liang.c",
            "hyphenation_liang.h",
            "hyphenation.c",
            "hyphenation.h",
            "typesetting.c",
            "typesetting_harfbuzz.c",
            "typesetting_harfbuzz.h",
            "linebreak.c",
            "linebreak.h",
            "lineflow.c",
            "lineflow.h",
            "line_reconstruct.c",
            "line_reconstruct.h",
            "line_discretionary.c",
            "line_discretionary.h",
            "typesetting_marks.h",
            "typesetting_shape.c",
            "typesetting_digits.c",
            "paragraph_results.c",
            "typesetting_rows.c",
            "typesetting_rows.h",
            "typesetting_window.c",
            "typesetting_window.h",
            "typesetting_run_text.c",
            "typesetting_run_text.h",
            "typesetting_digits.h",
            "typesetting_shape.h",
            "typesetting_analysis.c",
            "typesetting_analysis.h",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "line_compose.h",
            "lineflow_internal.c",
            "lineflow_internal.h",
        }:
            raise SystemExit(f"lower layer depends on typesetting: {path}")
        external = re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', path.read_text(), re.M)
        for name in external:
            if (
                (name.startswith("hb") and name.endswith(".h"))
                or "SheenBidi" in name
                or re.fullmatch(r"SB[A-Z]\w*\.h", name)
            ):
                permitted = (
                    {
                        "typesetting_harfbuzz.c",
                        "font_opentype.c",
                        "font_outline.c",
                        "text_svg.c",
                        "text_svg_internal.h",
                        "text_svg_pdf.c",
                        "text_svg_pdf_fonts.c",
                        "text_svg_publication.c",
                        "text_svg_web_fonts.c",
                    }
                    if name.startswith("hb")
                    else {"typesetting_analysis.c"}
                )
                if path.name not in permitted:
                    raise SystemExit(f"backend headers leak outside adapter: {path}")
    for target, forbidden in (
        (
            "litryn_core",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|typesetting|linebreak|lineflow|line_reconstruct|line_discretionary|unibreak|utf8proc|sheenbidi|harfbuzz",
        ),
        (
            "litryn_typesetting",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|editing|harfbuzz|linebreak|lineflow|line_reconstruct|line_discretionary|unibreak",
        ),
        (
            "litryn_editing",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|linebreak|lineflow|line_reconstruct|line_discretionary|unibreak|harfbuzz",
        ),
        (
            "litryn_typesetting_harfbuzz",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|linebreak|lineflow|line_reconstruct|line_discretionary|unibreak",
        ),
        (
            "litryn_linebreak",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|editing|harfbuzz|sheenbidi|utf8proc|lineflow|line_reconstruct|line_discretionary",
        ),
        (
            "litryn_lineflow",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|editing|harfbuzz|sheenbidi|utf8proc|unibreak|line_reconstruct|line_discretionary",
        ),
        (
            "litryn_line_reconstruct",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|editing|harfbuzz|sheenbidi|utf8proc|unibreak|line_discretionary",
        ),
        (
            "litryn_line_discretionary",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|line_compose|editing|harfbuzz|sheenbidi|unibreak|line_reconstruct",
        ),
        (
            "litryn_line_compose",
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|justification|editing|harfbuzz|sheenbidi|utf8proc|unibreak",
        ),
    ):
        for body in re.findall(r"target_link_libraries\(" + target + r"\s+(.*?)\)", cmake, re.S):
            if re.search(forbidden, body, re.I):
                raise SystemExit(f"invalid dependency on {target}: {body}")
    linebreak = ROOT / "src/linebreak.h"
    line_dictionary = ROOT / "src/line_dictionary.h"
    if dependencies(linebreak) != {typesetting, line_dictionary}:
        raise SystemExit("linebreak interface must depend only on typesetting and word lists")
    if dependencies(ROOT / "src/linebreak.c") != {
        linebreak,
        ROOT / "src/typesetting_rows.h",
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("linebreak implementation acquired unrelated authority")
    # A word list reads its pack and segments a run: core types only, no text model.
    if dependencies(line_dictionary) != {
        ROOT / "include/litryn/allocator.h",
        ROOT / "include/litryn/result.h",
        ROOT / "include/litryn/types.h",
    } or dependencies(ROOT / "src/line_dictionary.c") != {
        line_dictionary,
        ROOT / "src/resource_digest.h",
    }:
        raise SystemExit("word lists acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if linebreak in transitive and path.name not in DISPLAY_CONSUMERS | {
            "paragraph_key.c",
            "paragraph_key.h",
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "hyphenation_liang.c",
            "hyphenation_liang.h",
            "hyphenation.c",
            "hyphenation.h",
            "linebreak.c",
            "lineflow.c",
            "lineflow.h",
            "line_reconstruct.c",
            "line_reconstruct.h",
            "line_discretionary.c",
            "line_discretionary.h",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "line_compose.h",
            "lineflow_internal.c",
            "lineflow_internal.h",
        }:
            raise SystemExit(f"lower layer depends on linebreak: {path}")
        includes = re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', path.read_text(), re.M)
        for name in includes:
            if "libunibreak" in name or Path(name).name in {
                "linebreakdef.h",
                "unibreakbase.h",
                "unibreakdef.h",
                "eastasianwidthdef.h",
            }:
                # The UAX #14 backend and its class table, for the runs a word list divides.
                if path.name != "linebreak.c" or name not in {
                    "libunibreak/src/linebreak.h",
                    "libunibreak/src/linebreakdef.h",
                }:
                    raise SystemExit(f"libunibreak headers leaked: {path}")
    print("PASS: linebreak -> typesetting; private UAX14 backend, no upward/core edge")
    lineflow = ROOT / "src/lineflow.h"
    layout_unit = ROOT / "src/layout_unit.h"
    if dependencies(lineflow) != {linebreak, layout_unit} or dependencies(layout_unit) != {
        quantity_header
    }:
        raise SystemExit("lineflow/measurement interfaces acquired unrelated dependencies")
    engine = ROOT / "src/lineflow_internal.h"
    if dependencies(ROOT / "src/lineflow.c") != {engine}:
        raise SystemExit("lineflow implementation acquired unrelated authority")
    if dependencies(ROOT / "src/layout_unit.c") != {layout_unit, ROOT / "src/integer_ratio.h"}:
        raise SystemExit("layout measurement acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if {lineflow, layout_unit} & transitive and path.name not in DISPLAY_CONSUMERS | {
            "page_geometry.c",
            "page_geometry.h",
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "lineflow.c",
            "lineflow.h",
            "layout_unit.c",
            "affine.c",
            "path_geometry.c",
            "publishing_columns.c",
            "publishing_paper.c",
            "publishing_anchors.c",
            "publishing_place.c",
            "line_reconstruct.c",
            "line_reconstruct.h",
            "line_discretionary.c",
            "line_discretionary.h",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "paragraph_record.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "line_compose.h",
            "lineflow_internal.c",
            "lineflow_internal.h",
            # The next tab stop in layout units, for the composers' fold and line search.
            "tab_stop.h",
        }:
            raise SystemExit(f"lower layer depends on lineflow/measurement: {path}")
        text = path.read_text()
        if "SBParagraphCreateLine" in text:
            raise SystemExit(f"a line's order read from other than its shaped levels: {path}")
        if "SBAllocatorSetDefault" in text:
            raise SystemExit(f"production must not install a global SheenBidi allocator: {path}")
    print(
        "PASS: lineflow -> linebreak; lines ordered by their shaped levels, exact measurement, "
        "no reverse edge"
    )
    reconstruct = ROOT / "src/line_reconstruct.h"
    shape = ROOT / "src/typesetting_shape.h"
    if dependencies(reconstruct) != {lineflow} or dependencies(ROOT / "src/line_reconstruct.c") != {
        reconstruct,
        shape,
    }:
        raise SystemExit("reconstruction acquired unrelated authority")
    rows = ROOT / "src/typesetting_rows.h"
    if dependencies(rows) != {typesetting, ROOT / "include/litryn/vector.h"} or dependencies(
        ROOT / "src/typesetting_rows.c"
    ) != {rows, analysis}:
        raise SystemExit("shaping rows acquired unrelated authority")
    # What a paragraph's row holds for the stages after shaping: records it knows nothing of.
    if dependencies(ROOT / "src/paragraph_results.h") != {
        ROOT / "src/blocks.h",
        ROOT / "src/stage_work.h",
        ROOT / "include/litryn/types.h",
        ROOT / "include/litryn/vector.h",
    } or dependencies(ROOT / "src/paragraph_results.c") != {rows}:
        raise SystemExit("paragraph results acquired unrelated authority")
    window = ROOT / "src/typesetting_window.h"
    if dependencies(window) != {rows} or dependencies(ROOT / "src/typesetting_window.c") != {
        window,
        analysis,
    }:
        raise SystemExit("the edges of kept shaping acquired unrelated authority")
    if dependencies(shape) != {typesetting, ROOT / "include/litryn/vector.h"} or dependencies(
        ROOT / "src/typesetting_shape.c"
    ) != {shape}:
        raise SystemExit("shared shape validation acquired unrelated authority")
    run_text = ROOT / "src/typesetting_run_text.h"
    if dependencies(run_text) != {typesetting} or dependencies(
        ROOT / "src/typesetting_run_text.c"
    ) != {run_text}:
        raise SystemExit("the rules of a run's text acquired unrelated authority")
    digits = ROOT / "src/typesetting_digits.h"
    # Which digits of a number its text holds itself is found by reading the paragraph around it as
    # the text's own shaping does.
    if dependencies(digits) != {typesetting, label_digits} or dependencies(
        ROOT / "src/typesetting_digits.c"
    ) != {digits, ROOT / "src/typesetting_analysis.h", run_text, shape, ROOT / "src/utf8.h"}:
        raise SystemExit("the digits of a face acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if reconstruct in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "line_reconstruct.c",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "line_compose.h",
        }:
            raise SystemExit(f"lower layer depends on reconstruction: {path}")
        if shape in transitive and path.name not in {
            "typesetting.c",
            "typesetting_shape.c",
            "typesetting_digits.c",
            "line_reconstruct.c",
            "line_discretionary.c",
        }:
            raise SystemExit(f"shape publication helper exposed outside its owners: {path}")
    discretionary = ROOT / "src/line_discretionary.h"
    if dependencies(discretionary) != {lineflow} or dependencies(
        ROOT / "src/line_discretionary.c"
    ) != {ROOT / "src/line_discretionary_internal.h", shape, ROOT / "src/utf8.h"}:
        raise SystemExit("discretionary shaping acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if discretionary in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "line_discretionary.c",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "line_compose.h",
        }:
            raise SystemExit(f"lower/sibling layer depends on discretionary shaping: {path}")
        if "#include <utf8proc.h>" in path.read_text() and path.name not in {
            "deleted_space.c",
            "text_seam.c",
            "typesetting.c",
            "typesetting_rows.c",
            "line_discretionary.c",
            "cluster_parts.c",
        }:
            raise SystemExit(f"unexpected consumer of Unicode properties: {path}")
    print(
        "PASS: reconstruction/discretionary siblings -> lineflow; shared coordinate-domain validation"
    )
    compose = ROOT / "src/line_compose.h"
    if dependencies(compose) != {
        reconstruct,
        discretionary,
        ROOT / "src/edit_map.h",
        ROOT / "src/line_plan.h",
    } or dependencies(ROOT / "src/line_compose.c") != {ROOT / "src/line_compose_internal.h"}:
        raise SystemExit("composition acquired unrelated authority")
    if dependencies(engine) != {
        lineflow,
        ROOT / "include/litryn/vector.h",
        ROOT / "src/shaped_fragment.h",
    } or dependencies(ROOT / "src/lineflow_internal.c") != {
        engine,
        # The greedy search measures a range holding a tab as the composer's fold does.
        ROOT / "src/tab_stop.h",
        # A paragraph's runs are placed by what the rows of its shaping advance, and what a row's
        # runs measure together is kept with the row.
        ROOT / "src/typesetting_rows.h",
        ROOT / "src/paragraph_results.h",
    }:
        raise SystemExit("lineflow engine acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if compose in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            *RUN_RECORDS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "line_compose.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "line_plan.h",
            "line_compose_internal.c",
            "line_compose_internal.h",
            "justification_internal.c",
            "justification_internal.h",
            "discretionary_certificate.h",
            "line_discretionary_internal.h",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification.h",
        }:
            raise SystemExit(f"lower/sibling layer depends on composition: {path}")
        if engine in transitive and path.name not in {
            "lineflow.c",
            "lineflow_internal.c",
            "line_compose_internal.c",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
        }:
            raise SystemExit(f"private flow engine exposed outside its owners: {path}")
    print(
        "PASS: composition -> patch siblings; shared private selection/bidi engine; no reverse edge"
    )
    justification = ROOT / "src/justification.h"
    ratio = ROOT / "src/integer_ratio.h"
    if dependencies(justification) != {compose, ROOT / "src/line_records.h"} or dependencies(
        ROOT / "src/justification.c"
    ) != {ROOT / "src/justification_internal.h"}:
        raise SystemExit("justification acquired unrelated authority")
    if dependencies(ROOT / "src/integer_ratio.c") != {ratio}:
        raise SystemExit("integer ratio helper acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if justification in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "run_rules.c",  # A maths bar shares its glyphs' justified shift.
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "justification.c",
            "line_records.c",
            "line_records.h",
            "justification_internal.c",
            "justification_internal.h",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
        }:
            raise SystemExit(f"lower layer depends on justification: {path}")
        if ratio in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion.h",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "shaped_fragment.h",
            "fragment_measure.c",
            "fragment_measure.h",
            "integer_ratio.c",
            "layout_unit.c",
            "path_geometry.c",
            "page_geometry.c",
            "publishing_anchors.c",
            "publishing_place.c",
            "publishing_tree_plans.c",
            "source_length.c",
            "justification_internal.c",
            "paragraph_score.c",
            "paragraph_spacing.c",
        }:
            raise SystemExit(f"integer ratio helper exposed outside owners: {path}")
    for body in re.findall(r"target_link_libraries\(litryn_justification\s+(.*?)\)", cmake, re.S):
        if re.search(
            r"glyph_geometry|pagination|block_layout|line_geometry|tracking|margin_protrusion|font_expansion|paragraph_optimizer|hyphenation|editing|harfbuzz|sheenbidi|utf8proc|unibreak",
            body,
            re.I,
        ):
            raise SystemExit("justification acquired a backend dependency")
    for name, allowed in (
        ("margin_protrusion.h", {"tracking.h"}),
        (
            "margin_protrusion.c",
            {
                "margin_protrusion.h",
                "fragment_measure.h",
                "integer_ratio.h",
            },
        ),
    ):
        includes = set(
            re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', (ROOT / "src" / name).read_text(), re.M)
        )
        if includes != allowed:
            raise SystemExit("margin protrusion acquired external authority")
    tracking = ROOT / "src/tracking.h"
    for path, transitive in reachable.items():
        if tracking in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
        }:
            raise SystemExit(f"lower layer depends on tracking: {path}")
    links = re.findall(r"target_link_libraries\(litryn_tracking\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::font_expansion"]:
        raise SystemExit("tracking must depend only on font expansion")
    glyph_geometry = ROOT / "src/glyph_geometry.h"
    for path, transitive in reachable.items():
        if glyph_geometry in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
        }:
            raise SystemExit(f"lower layer depends on glyph geometry: {path}")
    links = re.findall(r"target_link_libraries\(litryn_glyph_geometry\s+(.*?)\)", cmake, re.S)
    if links != ["PUBLIC litryn::pagination"]:
        raise SystemExit("glyph geometry must depend only on pagination")
    print("PASS: glyph geometry -> pagination; no reverse edge")
    pagination = ROOT / "src/pagination.h"
    for path, transitive in reachable.items():
        if pagination in transitive and path.name not in DISPLAY_CONSUMERS | {
            *PAGINATION_SOURCES,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
        }:
            raise SystemExit(f"lower layer depends on pagination: {path}")
    links = re.findall(r"target_link_libraries\(litryn_pagination\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::block_layout"]:
        raise SystemExit("pagination must depend only on block layout")
    print("PASS: pagination -> block layout; no reverse edge")
    block = ROOT / "src/block_layout.h"
    for path, transitive in reachable.items():
        if block in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            "block_layout.c",
            *PAGINATION_SOURCES,
            "pagination.h",
        }:
            raise SystemExit(f"lower layer depends on block layout: {path}")
    links = re.findall(r"target_link_libraries\(litryn_block_layout\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::line_geometry"]:
        raise SystemExit("block layout must depend only on line geometry")
    print("PASS: block layout -> line geometry; no reverse edge")
    geometry = ROOT / "src/line_geometry.h"
    for path, transitive in reachable.items():
        if geometry in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            "line_geometry.c",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
        }:
            raise SystemExit(f"lower layer depends on line geometry: {path}")
    links = re.findall(r"target_link_libraries\(litryn_line_geometry\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::margin_protrusion"]:
        raise SystemExit("line geometry must depend only on margin protrusion")
    print("PASS: line geometry -> margin protrusion; no reverse edge")
    protrusion = ROOT / "src/margin_protrusion.h"
    for path, transitive in reachable.items():
        if protrusion in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            "margin_protrusion.c",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
        }:
            raise SystemExit(f"lower layer depends on margin protrusion: {path}")
    links = re.findall(r"target_link_libraries\(litryn_margin_protrusion\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::tracking"]:
        raise SystemExit("margin protrusion must depend only on tracking")
    print("PASS: margin protrusion -> tracking -> font expansion; no reverse edge")
    expansion = ROOT / "src/font_expansion.h"
    for path, transitive in reachable.items():
        if expansion in transitive and path.name not in DISPLAY_CONSUMERS | {
            *GLYPH_INPUTS,
            *GLYPH_ORDER,
            *GLYPH_ORIGINS,
            "glyph_geometry.c",
            "glyph_geometry.h",
            *PAGINATION_SOURCES,
            "pagination.h",
            "block_layout.c",
            "block_layout.h",
            "line_geometry.c",
            "line_geometry.h",
            "tracking.c",
            "tracking.h",
            "tracking_internal.h",
            "margin_protrusion.c",
            "margin_protrusion.h",
            "font_expansion.c",
            "font_expansion_internal.c",
            "font_expansion_internal.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
        }:
            raise SystemExit(f"lower layer depends on font expansion: {path}")
    links = re.findall(r"target_link_libraries\(litryn_font_expansion\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::justification"]:
        raise SystemExit("font expansion must depend only on justification")
    print("PASS: font expansion -> justification; shared exact fragment measurement")
    print(
        "PASS: justification -> composition; private integer ratio; no Unicode/backend dependency"
    )
    hyphenation = ROOT / "src/hyphenation.h"
    if dependencies(hyphenation) != {linebreak} or dependencies(ROOT / "src/hyphenation.c") != {
        hyphenation,
        ROOT / "src/typesetting_rows.h",
        ROOT / "include/litryn/vector.h",
    }:
        raise SystemExit("hyphenation acquired unrelated authority")
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        transitive = direct | set().union(*(reachable[p] for p in direct))
        if hyphenation in transitive and path.name not in {
            "composition_policy.c",
            "composition_policy.h",
            "text_layout.c",
            "text_layout_diagnostics.c",
            "text_layout_faces.c",
            "text_layout_features.c",
            "text_layout_notes.c",
            "text_layout_display.c",
            "text_layout_flow.c",
            "text_frame_setup.c",
            "text_frame_columns.c",
            "text_frame_objects.c",
            "text_frame_rooms.c",
            "text_paragraph_setup.c",
            "text_layout_internal.h",
            "native_presentation.c",
            "native_publication.c",
            # The hosts' pack loader, which supplies the provider's registry.
            "native_policy.c",
            "hyphenation_liang.c",
            "hyphenation_liang.h",
            "hyphenation.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_internal.h",
            "paragraph_reuse_internal.h",
            "paragraph_objects_internal.h",
            "paragraph_optimizer_fast.c",
            "paragraph_fast.h",
            "paragraph_key.c",
            "paragraph_spacing.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_starts.c",
            "note_areas.c",
            "paragraph_walk.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer.h",
            "paragraph_starts.h",
            "note_areas.h",
        }:
            raise SystemExit(f"lower/sibling layer depends on automatic hyphenation: {path}")
    # Explicit whitelist also excludes host filesystem/network and unrecognized backends.
    for name, allowed in (
        ("hyphenation.c", {"hyphenation.h", "litryn/vector.h", "typesetting_rows.h", "string.h"}),
        ("hyphenation.h", {"linebreak.h"}),
    ):
        includes = set(
            re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', (ROOT / "src" / name).read_text(), re.M)
        )
        if includes - allowed:
            raise SystemExit("hyphenation acquired an external implementation dependency")
    links = re.findall(r"target_link_libraries\(litryn_hyphenation\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::linebreak"]:
        raise SystemExit("hyphenation must link only downward to linebreak")
    print("PASS: hyphenation -> linebreak, no layout/Unicode/provider implementation dependency")
    liang = ROOT / "src/hyphenation_liang.h"
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        if liang in dependencies(path) and path.name not in {
            "hyphenation_liang.c",
            "text_layout.c",
            "text_layout_diagnostics.c",
            "text_layout_faces.c",
            "text_layout_features.c",
            "text_layout_notes.c",
            "native_policy.c",
        }:
            raise SystemExit(f"bundled provider leaked into another layer: {path}")
    expected_includes = {
        "hyphenation_liang.h": {"hyphenation.h", "litryn/vector.h"},
        "hyphenation_liang.c": {
            "hyphenation_liang.h",
            "hyphenation_liang_languages.h",
            "resource_digest.h",
            "string.h",
        },
    }
    for name, allowed in expected_includes.items():
        actual = set(
            re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', (ROOT / "src" / name).read_text(), re.M)
        )
        if actual != allowed:
            raise SystemExit(f"Liang provider acquired external authority: {name}")
    links = re.findall(r"target_link_libraries\(litryn_hyphenation_liang\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::hyphenation"]:
        raise SystemExit("Liang provider must link only generic hyphenation")
    run([sys.executable, str(ROOT / "tools/compile_hyphenation.py"), "--audit"])
    # The release's word lists for dictionary line breaking: pinned lists, their packs.
    run([sys.executable, str(ROOT / "tools/compile_line_dictionary.py"), "--audit"])
    # The release's font catalogue: pinned faces and licences, and the table the hosts compile in.
    run([sys.executable, str(ROOT / "tools/font_catalogue.py"), "--check"])
    run([sys.executable, str(ROOT / "tools/test_font_catalogue.py")])
    print("PASS: optional Liang provider -> generic hyphenation, audited packs read on first use")
    # Exact include ownership for selected plans and transient candidate helpers.
    helper_owners = {
        "tracking_internal.h": {
            "tracking.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_fast.c",
        },
        "font_expansion_internal.h": {
            "font_expansion.c",
            "font_expansion_internal.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_fast.c",
        },
        "shaped_fragment.h": {
            "paragraph_optimizer.h",
            "lineflow_internal.h",
            "line_compose_internal.h",
        },
        "fragment_measure.h": {
            "composition_policy.c",
            "glyph_geometry.c",
            "fragment_measure.c",
            "justification_internal.c",
            "font_expansion_internal.c",
            "margin_protrusion.c",
            "tracking.c",
        },
        "line_compose_internal.h": {
            "line_compose.c",
            "line_compose_internal.c",
            "paragraph_optimizer_internal.h",
        },
        "justification_internal.h": {
            "justification.c",
            "justification_internal.c",
            "paragraph_optimizer_internal.h",
        },
        "line_discretionary_internal.h": {"line_discretionary.c", "line_compose_internal.c"},
        "discretionary_certificate.h": {
            "composition_policy.h",
            "paragraph_optimizer.h",
            "line_compose_internal.h",
        },
        "paragraph_optimizer.h": {
            "composition_policy.h",
            "paragraph_optimizer_internal.h",
            "text_layout.c",
            "native_presentation.c",
            "native_publication.c",
        },
        "paragraph_fast.h": {"paragraph_optimizer_fast.c", "paragraph_spacing.c"},
        "paragraph_optimizer_internal.h": {
            "paragraph_fast.h",
            "paragraph_optimizer.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_fast.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse_internal.h",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_score.h",
            "paragraph_search_oracle.c",
            "paragraph_search_oracle.h",
        },
        "paragraph_reuse_internal.h": {
            "paragraph_reuse.c",
            "paragraph_note_measurements.c",
            "paragraph_objects_internal.h",
        },
        "paragraph_objects_internal.h": {
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_walk.c",
        },
        "paragraph_starts.h": {"paragraph_optimizer.h", "paragraph_starts.c"},
        "paragraph_score.h": {
            "paragraph_optimizer.c",
            "paragraph_optimizer_internal.c",
            "paragraph_optimizer_fast.c",
            "paragraph_balance.c",
            "paragraph_candidates.c",
            "paragraph_replay.c",
            "paragraph_plan_output.c",
            "paragraph_plan_read.c",
            "paragraph_regions.c",
            "paragraph_tables.c",
            "paragraph_region_store.c",
            "paragraph_bands.c",
            "paragraph_notes.c",
            "paragraph_objects.c",
            "paragraph_objects_walk.c",
            "paragraph_note_measurements.c",
            "paragraph_reuse.c",
            "paragraph_record.c",
            "paragraph_resume.c",
            "paragraph_score.c",
            "paragraph_search_oracle.c",
        },
    }
    exact = {
        "publishing.h": {
            "authored_origin.h",
            # Its work counts what it did with its records as every stage does.
            "stage_work.h",
            "affine.h",
            "path_geometry.h",
            "quantity.h",
            "presentation_value.h",
            "litryn/vector.h",
            "semantic_index.h",
            # Colour and gradient values, a leaf reader over quantities (LANGUAGE §5).
            "color_value.h",
            # Tab stop lists its paragraph records share by handle, a leaf (LANGUAGE §4).
            "tab_table.h",
            # Dash and gradient stop lists its records share by handle, a leaf (LANGUAGE §5).
            "stop_table.h",
            # How the lengths an edit writes were given (litryn_form_given), for its planners.
            "source_length.h",
            # The JPEG, PNG and TIFF header readers' refusals, leaves: one map from each to its
            # problem serves the graph and every decoder's caller.
            "jpeg.h",
            "png_header.h",
            "tiff.h",
            # How an image's pixels are shown (orientation, colour space), whose refusal maps to
            # its problem here as the readers' do.
            "image_colour.h",
        },
        "affine.h": {"litryn/result.h", "litryn/types.h"},
        "affine.c": {"affine.h", "layout_unit.h"},
        "path_geometry.h": {"litryn/result.h", "litryn/types.h", "litryn/vector.h"},
        "path_geometry.c": {
            "path_geometry.h",
            "integer_ratio.h",
            "layout_unit.h",
        },
        "turn_map.h": {"litryn/result.h"},
        # A shadow's and a glow's pixels (LANGUAGE §5): coverage of flattened outlines, the
        # blur and the PNG, integer only on the caller's allocator, a leaf the scene paints from.
        "effect_raster.h": {
            "affine.h",
            "litryn/allocator.h",
            "litryn/result.h",
            "path_geometry.h",
        },
        # Its PNG: rows filtered and chunks closed by png_header.h, compressed by core's deflate
        # and, for a reader of its pixels, inflated by core's inflater (pdf.h).
        "effect_raster.c": {
            "effect_raster.h",
            "deflate.h",
            "litryn/vector.h",
            "pdf.h",
            "png_header.h",
        },
        # The publishing graph: its parts share publishing_internal.h, the graph's private state
        # and the calls they make into each other.
        "publishing_internal.h": {
            "authored_reads.h",
            "publishing.h",
            # Where a text stands, for the graph as one text sees it.
            "publishing_text.h",
            # A list option's one reader (litryn_publish_list): a sequence or one bare item.
            "authored_value.h",
            "command_names.h",
            "command_value.h",
            "parser_cursor.h",
            # How its edits write a length and a line: the one writer of generated source.
            "source_form.h",
        },
        "publishing.c": {
            "publishing.h",
            "publishing_internal.h",
            "library.h",
            "litryn/vector.h",
            "litryn/syntax.h",
            "presentation_value.h",
            "command_names.h",
            "color_value.h",
            # A shadow's and a glow's grid: their pixels are bounded where the option is located.
            "effect_raster.h",
            # Each option's words, where a `\\let` named like one is an error (LANGUAGE §12).
            "value_matrix.h",
            # Each hint's and warning's text, from the one problem catalogue.
            "problem_text.h",
            "source_length.h",
        },
        "publishing_values.c": {
            "publishing_internal.h",
            "authored_value.h",
            "color_value.h",
            "command_value.h",
            "library.h",
            "litryn/vector.h",
            # What a tab's leader may hold: characters of text.
            "utf8.h",
            "value_matrix.h",
        },
        "publishing_styles.c": {
            "publishing_internal.h",
            "authored_value.h",
            "color_value.h",
            "litryn/vector.h",
            "parser_cursor.h",
            "presentation_value.h",
        },
        "publishing_objects.c": {
            "publishing_internal.h",
            "authored_value.h",
            "color_value.h",
            "library.h",
            "litryn/vector.h",
            # A placed PDF's page: its box is its natural size, read as the image is declared.
            "pdf.h",
            "presentation_value.h",
        },
        "publishing_tree.c": {
            "publishing_internal.h",
            "color_value.h",
            "command_value.h",
            "library.h",
            "litryn/vector.h",
            "parser_cursor.h",
        },
        "publishing_anchors.c": {"publishing_internal.h", "litryn/vector.h"},
        "publishing_place.c": {
            "publishing_internal.h",
            "integer_ratio.h",
            "layout_unit.h",
            "library.h",
            "litryn/vector.h",
            # A shape in text is keyed by its spelling's digest (litryn_publishing_drawn_key).
            "resource_digest.h",
        },
        "publishing_pages.c": {"publishing_internal.h", "litryn/vector.h"},
        "publishing_page_order.c": {"publishing_internal.h"},
        "publishing_frames.c": {"publishing_internal.h"},
        "publishing_text.h": {"publishing.h"},
        "publishing_text.c": {"publishing_text.h", "publishing_internal.h", "litryn/vector.h"},
        "publishing_paper.c": {"publishing_internal.h", "layout_unit.h", "litryn/vector.h"},
        "publishing_page_text.c": {"publishing_internal.h", "chunk_driver.h", "litryn/vector.h"},
        "publishing_columns.c": {"publishing_internal.h", "layout_unit.h", "litryn/vector.h"},
        "publishing_page_layout.c": {"publishing_internal.h", "litryn/vector.h"},
        "publishing_instances.c": {"publishing_internal.h", "litryn/vector.h"},
        "publishing_layers.c": {"publishing_internal.h", "litryn/vector.h"},
        "publishing_expand.c": {"publishing_internal.h", "library.h", "litryn/vector.h"},
        "publishing_off_page.c": {"publishing_internal.h", "litryn/vector.h"},
        "publishing_carry.c": {"publishing_internal.h", "library.h"},
        "publishing_asked.c": {
            "publishing_internal.h",
            "authored_value.h",
            "litryn/vector.h",
            "presentation_value.h",
        },
        "publishing_tables.c": {"publishing_internal.h", "library.h", "litryn/vector.h"},
        "publishing_left_out.c": {
            "publishing_internal.h",
            # An option that is out still says where its object stood, where it is an exact length.
            "affine.h",
            "authored_value.h",
            "quantity.h",
            "litryn/vector.h",
            # What stands in for each problem, from the one problem catalogue.
            "problem_text.h",
        },
        "publishing_warnings.c": {
            "publishing_internal.h",
            "library.h",
            "litryn/vector.h",
            "presentation_value.h",
        },
        # The numbered semantic index: its records, and the files that number, diagnose and read them.
        "semantic_numbers.h": {"chunk_driver.h", "semantic_index.h"},
        "semantic_numbers.c": {"semantic_numbers.h"},
        "semantic_counters.c": {"semantic_numbers.h", "record_room.h"},
        "semantic_problems.c": {"semantic_numbers.h"},
        "semantic_lookup.c": {"semantic_numbers.h"},
        # What an item gives the index, gathered and made one record.
        "semantic_facts.c": {"semantic_index.h", "record_room.h"},
        # An item as it shows, stated by whoever walks it.
        "semantic_showing.h": {"semantic_index.h"},
        "semantic_showing.c": {"semantic_showing.h"},
        # What a text repeated on pages asks of each, and its answers.
        "page_answers.h": {"held_text.h", "publishing.h", "litryn/vector.h"},
        "page_answers.c": {"page_answers.h", "typography_build.h"},
        "publishing_names.c": {
            "publishing_internal.h",
            "authored_value.h",
            "color_value.h",
            "command_value.h",
            "library.h",
            "litryn/vector.h",
            "presentation_value.h",
            "value_matrix.h",
            # A PNG's or JPEG's header, leaves: an image's natural size is its pixels at their
            # stored resolution, read when the graph locates its file, without decoding.
            "png_header.h",
            "jpeg.h",
            # A placed PDF's page: its box is its natural size, and its refusals are located at
            # the image, so the graph reads the page (never rendering it).
            "pdf.h",
            # A placed SVG: its natural size and refusals, read whole, as a PDF's page is.
            "svg.h",
            # The document's `date:`, read as \\today reads it.
            "date_names.h",
        },
        "publishing_plans.c": {
            "publishing_internal.h",
            "library.h",
            "litryn/vector.h",
            "parser_cursor.h",
            "presentation_value.h",
            "source_form.h",
            "source_length.h",
        },
        "publishing_page_plans.c": {
            "publishing_internal.h",
            "color_value.h",
            "command_names.h",
            "litryn/vector.h",
            "presentation_value.h",
            "source_form.h",
            "source_length.h",
        },
        "publishing_box_plans.c": {
            "publishing_internal.h",
            "color_value.h",
            "library.h",
            "litryn/vector.h",
            "source_form.h",
            "source_length.h",
        },
        "publishing_tree_plans.c": {
            "publishing_internal.h",
            "color_value.h",
            "command_names.h",
            "integer_ratio.h",
            "litryn/vector.h",
            # A text wrap is written by the one planner of an object's options.
            "object_options.h",
            "source_form.h",
            "source_length.h",
            "value_matrix.h",
        },
        "png_header.h": {"litryn/result.h"},
        # A PNG's eXIf orientation is read as a JPEG's is.
        "png_header.c": {"exif.h", "png_header.h"},
        # EXIF's TIFF structure and XMP's text, read for orientation and resolution: a leaf with
        # no allocation.
        "exif.h": set(),
        "exif.c": {"exif.h"},
        # An embedded ICC profile judged in place, a leaf with no allocation.
        "icc.h": set(),
        "icc.c": {"icc.h"},
        # The in-tree JPEG profile (decoder and header), a leaf on the caller's allocator; its
        # header carries the EXIF resolution and the profile's verdict.
        "jpeg.h": {"exif.h", "icc.h", "litryn/allocator.h", "litryn/result.h"},
        "jpeg.c": {"exif.h", "jpeg.h"},
        # The in-tree TIFF profile (header and decoder), a leaf on the caller's allocator: IFD0's
        # orientation and resolution by EXIF's reader, Deflate strips by the placed-PDF inflater.
        "tiff.h": {"exif.h", "litryn/allocator.h", "litryn/result.h"},
        "tiff.c": {"tiff.h", "pdf.h"},
        # An image's orientation and colour space, the one place they are chosen: the JPEG, PNG
        # and TIFF headers, the ICC judge, and the placed-PDF inflater for a PNG's iCCP.
        "image_colour.h": {"litryn/allocator.h", "litryn/result.h"},
        "image_colour.c": {"image_colour.h", "icc.h", "jpeg.h", "pdf.h", "png_header.h", "tiff.h"},
        # The placed-PDF page reader with its own inflater, a leaf on the caller's allocator; its
        # PDF/X-4 scan takes ICC versions by the judge's rule.
        "pdf.h": {"litryn/allocator.h", "litryn/result.h"},
        "pdf.c": {"pdf.h", "icc.h"},
        # The in-tree compressor PDF output's streams are made with, a leaf on the caller's
        # allocator; its tests hold it to the placed-PDF inflater and the pinned zlib.
        "deflate.h": {"litryn/allocator.h", "litryn/result.h"},
        "deflate.c": {"deflate.h"},
        # The placed-SVG reader: XML and SVG into native paint items, on the caller's allocator.
        "svg.h": {"affine.h", "litryn/allocator.h", "litryn/result.h", "path_geometry.h"},
        "svg.c": {"svg.h"},
        "color_value.h": {
            "gradient.h",
            "litryn/authored.h",
            "litryn/source.h",
            "quantity.h",
            "semantic_flow.h",
            "ink.h",
            # The lists a line's dash and a gradient's stops are held in (LANGUAGE §5).
            "stop_table.h",
        },
        # A gradient's stops and form (LANGUAGE §5), a leaf the colour readers, typography, the
        # text display (gradient text) and the writers share.
        "gradient.h": {"ink.h", "quantity.h"},
        # A spot ink's name is a String, decoded as every String is.
        "color_value.c": {"color_value.h", "authored_value.h"},
        # What a colour prints as and its preview (LANGUAGE §5), a leaf every painter shares.
        "ink.h": {"litryn/types.h"},
        "ink.c": {"ink.h"},
        # Shared tab stop lists (LANGUAGE §4), a leaf on the caller's allocator: the graph, the
        # typography store and typesetting each hold one.
        "tab_align.h": set(),
        "tab_table.h": {"litryn/vector.h", "tab_align.h"},
        "tab_table.c": {"tab_table.h"},
        # Shared dash and gradient stop lists (LANGUAGE §5), a leaf on the caller's allocator: the
        # graph, the typography store, a presentation and a text display each hold one.
        "stop_table.h": {"gradient.h", "litryn/vector.h", "quantity.h"},
        "stop_table.c": {"stop_table.h"},
        # Content-addressed `protrusion-amounts` tables (LANGUAGE §6), a leaf on the caller's
        # allocator: a composition spec names its table by digest, typography and a document
        # result each hold those they resolved.
        "protrusion_table.h": {"litryn/types.h", "litryn/vector.h"},
        "protrusion_table.c": {"protrusion_table.h"},
        # Names and other text held whole in blocks that never move, a leaf on the caller's
        # allocator: the semantic index, the graph, typography and their copies each hold one.
        "held_text.h": {"litryn/allocator.h", "litryn/result.h"},
        "held_text.c": {"held_text.h"},
        "counter_format.h": set(),
        "counter_format.c": {"counter_format.h"},
        # Dates as \\today prints them (LANGUAGE "\\today"), a leaf: the graph reads `date:`, typography
        # writes a date, the hosts give one; its names are generated (tools/date_names.mjs).
        "date_names.h": set(),
        "date_text.c": {"date_names.h"},
        "date_names.c": {"date_names.h"},
        # Maths notation (LANGUAGE §12), a leaf on the caller's allocator: the graph refuses
        # where maths stands and shaping lays its atoms out.
        "math_parse.h": {"litryn/allocator.h", "litryn/types.h"},
        "math_parse.c": {"math_parse.h", "close_name.h", "litryn/vector.h", "utf8.h"},
        # The name closest to one that names nothing, a leaf maths and `litryn compile` share.
        "close_name.h": {"litryn/allocator.h", "litryn/result.h", "litryn/types.h"},
        "close_name.c": {"close_name.h"},
        # Maths layout by TeX's rules on a face read through callbacks: provider-free.
        "math_layout.h": {"math_parse.h"},
        "math_layout.c": {"math_layout.h", "litryn/vector.h", "utf8.h"},
        # A parsed formula as MathML, a leaf: a tagged PDF's Formula carries it as its file.
        "math_mathml.h": {"litryn/vector.h", "math_parse.h"},
        "math_mathml.c": {"math_mathml.h"},
        # Reflowable output's leaves (OUTPUT "HTML and EPUB"): well-formed XHTML text, a stored
        # ZIP archive, and an EPUB 3 package of files the app's HTML writer made.
        "xhtml.h": {"litryn/vector.h"},
        "xhtml.c": {"xhtml.h"},
        "zip_store.h": {"litryn/vector.h"},
        "zip_store.c": {"zip_store.h"},
        "epub_package.h": {"litryn/vector.h"},
        "epub_package.c": {"epub_package.h", "xhtml.h", "zip_store.h"},
        # An OpenType font's licence and names, read and renamed from its bytes alone.
        "sfnt_names.h": {"litryn/vector.h"},
        "sfnt_names.c": {"sfnt_names.h"},
        "document_config.h": {"protrusion_table.h", "quantity.h", "publishing.h"},
        "document_config.c": {
            "document_config.h",
            "library.h",
            "authored_value.h",
            "presentation_value.h",
            # How an option list written into spaces its options.
            "source_form.h",
            "utf8.h",
            "value_matrix.h",
        },
        # An object's options as source edits, in text and a page object's text wrap, its option
        # lists written by options_plan and a size brought along spelled as the editor's lengths are.
        "object_options.h": {"document_config.h"},
        "object_options.c": {"object_options.h", "source_length.h"},
        # A command's source edits as it plans them, complete once what stands beside them reads as it
        # did and the lines that go in or out with them have moved.
        "source_change.h": {
            "litryn/authored.h",
            "litryn/source.h",
            "litryn/syntax.h",
            "litryn/vector.h",
            "source_form.h",
        },
        "source_change.c": {"edit_general.h", "source_change.h"},
        # A table's cells joined as one source edit, its option lists written by options_plan.
        "list_level.h": {"litryn/source.h", "litryn/syntax.h", "source_change.h"},
        "list_level.c": {
            "edit_general_internal.h",
            "list_level.h",
            "semantic_index.h",
            "source_form.h",
        },
        "table_read.h": {"litryn/source.h", "litryn/syntax.h", "litryn/vector.h"},
        "table_read.c": {"edit_general_internal.h", "table_read.h"},
        "table_edit.h": {
            "litryn/authored.h",
            "litryn/source.h",
            "litryn/syntax.h",
            "source_change.h",
        },
        "table_edit.c": {
            "authored_edit.h",
            "document_config.h",
            "edit_general_internal.h",
            "source_edits.h",
            "source_form.h",
            "table_edit.h",
            "table_read.h",
        },
        "value_matrix.h": {"command_names.h"},
        "value_matrix_rows.h": set(),
        "value_matrix.c": {"value_matrix.h", "value_matrix_rows.h"},
        "page_box.h": {"litryn/types.h"},
        "page_box.c": {"page_box.h"},
        # A page's line boxes held by reference, shared by the editing index and the inspection.
        "page_line_boxes.h": {"litryn/allocator.h", "page_box.h"},
        "page_line_boxes.c": {"page_line_boxes.h"},
        "page_geometry.h": {"document_config.h", "layout_unit.h", "page_box.h"},
        "page_geometry.c": {"page_geometry.h", "integer_ratio.h", "publishing_text.h"},
        "unicode_word.h": {"litryn/result.h"},
        "unicode_word_data.h": {"litryn/types.h"},
        "unicode_word_data.c": {"unicode_word_data.h"},
        "unicode_word.c": {"unicode_word.h", "utf8.h", "unicode_word_data.h"},
        "native_edit.h": {"litryn/vector.h", "native_inspection.h", "page_line_boxes.h"},
        # turn_map.h: a turned cell's caret and hits go through the arithmetic that placed its
        # glyphs, header-only so the inspection module links no geometry.
        "native_edit.c": {"native_edit.h", "native_edit_order.h", "turn_map.h"},
        "native_edit_order.h": {"litryn/vector.h", "native_edit.h"},
        "native_edit_order.c": {"native_edit_order.h"},
        "native_pointer.h": {"native_edit.h"},
        "native_pointer.c": {"native_pointer.h"},
        "native_edit_capture.h": {"inspection_capture.h", "native_edit.h"},
        "native_edit_sources.c": {"native_edit_sources.h"},
        "native_edit_sources.h": {"native_edit_capture.h", "stage_work.h"},
        # Which pages and lines show what the last capture's did: a page by its paragraphs' chunks,
        # a line whose paragraph was made again by its items.
        "item_moves.h": {"forward_targets.h"},
        "item_moves.c": {"inspection_capture.h", "item_moves.h"},
        "page_moves.h": {"item_moves.h", "native_gap.h", "render_frame.h"},
        "page_moves.c": {"inspection_capture.h", "item_moves.h", "page_moves.h"},
        "cluster_parts.h": {"forward_targets.h", "litryn/vector.h"},
        "cluster_parts.c": {"cluster_parts.h", "utf8.h"},
        "native_edit_bounds.c": {"cluster_parts.h", "native_edit_capture.h", "stage_work.h"},
        "native_edit_regions.h": {"native_inspection.h"},
        "native_edit_regions.c": {"native_edit_regions.h"},
        "native_edit_capture.c": {
            "cluster_parts.h",
            "native_edit_capture.h",
            "native_edit_regions.h",
            "native_edit_sources.h",
            "unicode_word.h",
            "turn_map.h",
        },
        "native_inspection.h": {
            "litryn/allocator.h",
            "litryn/types.h",
            "page_box.h",
            "page_line_boxes.h",
            "record_ids.h",
        },
        "native_inspection.c": {"native_inspection.h", "hash_slot.h"},
        "hash_slot.h": {"litryn/types.h"},
        "eight_bytes.h": set(),
        "native_inspection_packet.h": {"native_edit.h", "litryn/vector.h", "stage_work.h"},
        "native_packet_numbers.h": {"native_edit.h", "litryn/vector.h"},
        "native_packet_numbers.c": {"native_packet_numbers.h"},
        "native_packet_internal.h": {"native_inspection_packet.h", "native_packet_numbers.h"},
        "native_packet_pages.c": {"native_packet_internal.h"},
        "native_packet_reader.c": {"native_packet_internal.h"},
        "native_inspection_packet.c": {"native_packet_internal.h", "turn_map.h"},
        "inspection_capture.h": {"native_inspection.h", "page_moves.h"},
        "native_gap.h": {"forward_targets.h", "render_frame.h"},
        "native_gap.c": {"native_gap.h"},
        "forward_targets.h": {
            "authored_edit.h",
            "driver_rows.h",
            "evaluated_view.h",
            "litryn/vector.h",
            "publishing.h",
            "stage_work.h",
        },
        "authored_children.h": {"litryn/authored.h"},
        "authored_origin.h": {"litryn/authored.h"},
        "authored_reads.h": {"authored_reuse.h"},
        "authored_reads.c": {
            "authored_reads.h",
            "authored_internal.h",
            "authored_origin.h",
            "edit_map.h",
        },
        "forward_target_internal.h": {"forward_targets.h"},
        "forward_scope.c": {"forward_target_internal.h"},
        "forward_target_plan.c": {"edit_general.h", "forward_target_internal.h"},
        "forward_gaps.c": {"forward_target_internal.h"},
        "forward_paragraph.c": {"edit_general.h", "forward_target_internal.h"},
        "forward_rows.c": {"forward_rows.h"},
        "forward_rows.h": {"driver_rows.h", "forward_targets.h"},
        "forward_targets.c": {
            "forward_rows.h",
            "forward_target_internal.h",
        },
        "deleted_space.h": {"litryn/types.h"},
        "deleted_space.c": {"deleted_space.h"},
        "text_seam.h": {"litryn/result.h"},
        "text_seam.c": {"text_seam.h", "utf8.h"},
        "inspection_capture.c": {"inspection_capture_internal.h", "turn_map.h"},
        "inspection_capture_internal.h": {
            "cluster_parts.h",
            "inspection_capture.h",
            "litryn/vector.h",
        },
        "inspection_segments.c": {"inspection_capture_internal.h"},
        "font_outline.h": {"inspection_capture.h", "litryn/vector.h"},
        "font_outline.c": {
            "font_outline.h",
            "font_opentype_internal.h",
            "hash_slot.h",
            "integer_ratio.h",
        },
        "font_resources.h": {"litryn/allocator.h", "litryn/types.h"},
        "font_resources.c": {"font_resources.h"},
        "text_display.h": {
            "edit_map.h",
            "font_resources.h",
            "glyph_geometry.h",
            "run_record.h",
            "page_box.h",
            "page_line_boxes.h",
            "ink.h",
            "gradient.h",
            "record_ids.h",
            "stage_work.h",
            "stop_table.h",
        },
        "text_display_internal.h": {"text_display.h"},
        "text_display.c": {"text_display_internal.h", "driver_rows.h"},
        "text_display_pages.c": {"text_display_internal.h"},
        "text_decorations.h": {
            "litryn/vector.h",
            "run_record.h",
            "stage_work.h",
            "text_itemize.h",
            "typesetting.h",
        },
        "text_decorations.c": {"text_decorations.h", "quantity.h"},
        "text_layout.h": {
            "text_display.h",
            "document_config.h",
            "composition_diagnostics.h",
            "stage_work.h",
        },
        "text_layout_internal.h": {"text_layout.h", "composition_policy.h"},
        "text_layout_display.c": {"text_layout_internal.h"},
        "text_layout_flow.c": {"text_layout_internal.h"},
        "text_frame_setup.c": {"text_layout_internal.h", "text_notes.h"},
        "text_frame_columns.c": {"text_layout_internal.h"},
        "text_frame_objects.c": {"text_layout_internal.h", "text_object_place.h"},
        "text_object_place.h": {"page_geometry.h", "text_paragraph.h"},
        "text_object_place.c": {"text_object_place.h"},
        "text_frame_rooms.c": {"text_layout_internal.h"},
        "text_paragraph_setup.c": {"text_layout_internal.h"},
        "text_layout_diagnostics.c": {
            "text_layout_internal.h",
            "typesetting_rows.h",
            "typography_build.h",
            "hyphenation_liang.h",
        },
        "text_layout_faces.c": {"text_layout_internal.h"},
        "text_layout_features.c": {"text_layout_internal.h"},
        "text_layout_notes.c": {"text_notes.h", "text_layout_internal.h"},
        "text_layout.c": {
            "text_notes.h",
            "text_layout_internal.h",
            "text_layout.h",
            "text_decorations.h",
            "composition_policy.h",
            "paragraph_optimizer.h",
            "hyphenation_liang.h",
        },
        "composition_policy.h": {
            "document_config.h",
            "justification.h",
            "label_digits.h",
            "discretionary_certificate.h",
            "margin_protrusion.h",
            "tracking.h",
            "paragraph_optimizer.h",
        },
        "composition_policy.c": {"composition_policy.h", "fragment_measure.h"},
        "render_frame.h": {"text_display.h", "evaluated_view.h"},
        "render_frame.c": {"render_frame.h"},
        "font_opentype.h": {"font_resources.h", "line_geometry.h", "math_layout.h"},
        "font_opentype_internal.h": {"font_opentype.h"},
        "font_opentype.c": {"font_opentype_internal.h"},
        "text_svg.h": {
            "affine.h",
            "image_colour.h",
            "litryn/vector.h",
            "path_geometry.h",
            "text_display.h",
        },
        # A glyph's outline for a shadow's raster through the raster's one float-to-integer
        # conversion; a turned table cell's text by the one turn arithmetic.
        "text_svg.c": {
            "text_svg.h",
            "text_svg_internal.h",
            "font_opentype_internal.h",
            "effect_raster.h",
            "turn_map.h",
        },
        # A placed PDF page's objects, read again for output (the PDF writer only); a glyph's
        # outline for a shadow's raster through the raster's one float-to-integer conversion.
        # A turned table cell's link box turns with its text by the one turn arithmetic.
        # A JPEG's ICC profile parts, written whole as /ICCBased. A PNG's chunks, whose data an
        # opaque file passes through to PDF as its own zlib stream. A TIFF's samples, decoded
        # again a band at a time for PDF's Flate streams. PDF/X-4's sRGB profile, and the digest
        # its file identifier is.
        "text_svg_pdf.c": {
            "text_svg_internal.h",
            "deflate.h",
            "font_opentype_internal.h",
            "icc.h",
            "jpeg.h",
            "pdf.h",
            "png_header.h",
            "resource_digest.h",
            "srgb_profile.h",
            "tiff.h",
            "effect_raster.h",
            "turn_map.h",
        },
        # The fonts PDF text is shown in, subset by HarfBuzz, named by their programs' digests.
        "text_svg_pdf_fonts.c": {"text_svg_internal.h", "resource_digest.h"},
        # The order a PDF page's content is written in.
        "text_svg_pdf_order.c": {"text_svg_internal.h"},
        # A publication's fonts, and the PDF objects its pages hold.
        "text_svg_lines.c": {"text_svg_internal.h"},
        "text_svg_publication.c": {"text_svg_internal.h", "font_opentype_internal.h", "pdf.h"},
        # Faces for reflowable output, subset by HarfBuzz to the text they set.
        "text_svg_web_fonts.h": {"font_resources.h", "litryn/vector.h"},
        "text_svg_web_fonts.c": {"text_svg_web_fonts.h", "font_opentype_internal.h"},
        # The writer the text files share: its PDF objects, Flate streams and font tables.
        "text_svg_internal.h": {
            "text_svg.h",
            "deflate.h",
            "font_opentype_internal.h",
            "hash_slot.h",
            "pdf.h",
        },
        # A geometry's records are held in glyph runs (run_record.h), its ids the session's.
        "glyph_geometry.h": {
            "chunk_driver.h",
            "edit_map.h",
            "run_record.h",
            "pagination.h",
            "paragraph_record.h",
            "stage_work.h",
        },
        "run_record.h": {
            "font_resources.h",
            "ink.h",
            "layout_unit.h",
            "line_compose.h",
            "record_ids.h",
            "stop_table.h",
            "typesetting.h",
            "litryn/allocator.h",
        },
        # turn_map.h: a rule on a line bent onto a path is told from a turned cell's by its glyphs'
        # one map, read by the arithmetic that placed them.
        "run_rules.c": {"run_record.h", "justification.h", "turn_map.h"},
        "run_record.c": {"run_record.h", "hash_slot.h", "quantity.h", "record_room.h"},
        # Where records of several kinds go in one piece of memory laid out before it is allocated.
        "record_room.h": set(),
        "record_ids.h": {"litryn/allocator.h", "litryn/result.h", "litryn/types.h"},
        # What a stage did with its records in one publication, counted by every stage.
        "stage_work.h": set(),
        # A path's effects stand its clusters in axes by the one turn arithmetic (turn_map.h).
        "glyph_order.h": {"pagination.h"},
        "glyph_order.c": {"glyph_order.h"},
        "glyph_inputs.h": {"margin_protrusion.h"},
        "glyph_inputs.c": {"glyph_inputs.h"},
        "glyph_origins.c": {"glyph_origins.h"},
        "glyph_origins.h": {"glyph_geometry.h"},
        "glyph_geometry.c": {
            "glyph_geometry.h",
            "driver_rows.h",
            "glyph_inputs.h",
            "glyph_order.h",
            "glyph_origins.h",
            "fragment_measure.h",
            "turn_map.h",
        },
        "pagination.h": {"block_layout.h", "edit_map.h", "page_geometry.h"},
        "pagination.c": {"pagination.h", "litryn/vector.h"},
        "pagination_flow.c": {"pagination.h", "litryn/vector.h"},
        # A block layout's paragraphs are a driver sequence keyed by line geometry's paragraphs.
        "block_layout.h": {"chunk_driver.h", "line_geometry.h", "record_ids.h", "stage_work.h"},
        "block_layout.c": {"block_layout.h", "litryn/vector.h"},
        # A geometry's paragraphs are a driver sequence (chunk_driver.h), its ids the session's.
        "line_geometry.h": {
            "chunk_driver.h",
            "margin_protrusion.h",
            "record_ids.h",
            "stage_work.h",
        },
        "line_geometry.c": {"line_geometry.h", "chunk_driver.h", "litryn/vector.h"},
        "fragment_measure.h": {"line_compose.h"},
        "fragment_measure.c": {"fragment_measure.h"},
        "tracking.h": {"font_expansion.h"},
        "tracking_internal.h": {"tracking.h"},
        "tracking.c": {
            "tracking_internal.h",
            "fragment_measure.h",
            "integer_ratio.h",
            "litryn/vector.h",
        },
        "margin_protrusion.h": {"tracking.h"},
        "margin_protrusion.c": {
            "margin_protrusion.h",
            "fragment_measure.h",
            "integer_ratio.h",
        },
        "font_expansion.h": {"justification.h"},
        "font_expansion.c": {
            "font_expansion.h",
            "font_expansion_internal.h",
            "integer_ratio.h",
            "litryn/vector.h",
        },
        "font_expansion_internal.h": {"font_expansion.h"},
        "font_expansion_internal.c": {
            "font_expansion_internal.h",
            "fragment_measure.h",
            "integer_ratio.h",
        },
        "shaped_fragment.h": {"layout_unit.h", "typesetting.h"},
        "line_plan.h": {"lineflow.h", "record_ids.h"},
        "line_compose_internal.h": {
            "line_compose.h",
            "discretionary_certificate.h",
            "shaped_fragment.h",
        },
        "discretionary_certificate.h": {"line_discretionary.h"},
        "line_compose_internal.c": {
            "line_compose_internal.h",
            "blocks.h",
            "lineflow_internal.h",
            "line_discretionary_internal.h",
            # A line's tabs, folded once into its width (LANGUAGE §4).
            "tab_stop.h",
        },
        "line_records.h": {"line_compose.h", "litryn/vector.h"},
        "line_records.c": {"line_records.h"},
        "justification_internal.h": {"justification.h", "litryn/vector.h"},
        "justification_internal.c": {
            "justification_internal.h",
            "integer_ratio.h",
            "fragment_measure.h",
            "litryn/vector.h",
        },
        "line_discretionary_internal.h": {"line_discretionary.h"},
        "paragraph_optimizer.h": {
            "chunk_driver.h",
            "composition_diagnostics.h",
            "edit_map.h",
            "shaped_fragment.h",
            "hyphenation.h",
            "record_ids.h",
            "stage_work.h",
            "tracking.h",
            "discretionary_certificate.h",
            "paragraph_record.h",
            "paragraph_starts.h",
            "note_areas.h",
        },
        "paragraph_optimizer.c": {"paragraph_optimizer_internal.h", "paragraph_score.h"},
        "paragraph_optimizer_internal.h": {
            "text_notes.h",
            "paragraph_plan_stage.h",
            "paragraph_optimizer.h",
            "line_compose_internal.h",
            "justification_internal.h",
            "driver_rows.h",
            "litryn/vector.h",
        },
        "paragraph_optimizer_internal.c": {
            "paragraph_optimizer_internal.h",
            "paragraph_key.h",
            "paragraph_score.h",
            "font_expansion_internal.h",
            "tracking_internal.h",
        },
        "paragraph_fast.h": {"lineflow_internal.h", "paragraph_optimizer_internal.h"},
        "paragraph_spacing.c": {"paragraph_fast.h", "typesetting_rows.h", "integer_ratio.h"},
        "paragraph_optimizer_fast.c": {
            "paragraph_fast.h",
            "paragraph_optimizer_internal.h",
            "paragraph_score.h",
            "paragraph_search_oracle.h",
            "lineflow_internal.h",
            "font_expansion_internal.h",
            "tracking_internal.h",
            "typesetting_rows.h",
        },
        "paragraph_score.h": {"paragraph_optimizer_internal.h"},
        "paragraph_score.c": {
            "paragraph_optimizer_internal.h",
            "paragraph_score.h",
            "integer_ratio.h",
        },
        "paragraph_search_oracle.h": {"paragraph_optimizer_internal.h"},
        "paragraph_search_oracle.c": {"paragraph_search_oracle.h", "paragraph_score.h"},
        "paragraph_plan_stage.c": {"paragraph_plan_stage.h"},
        "paragraph_plan_stage.h": {"litryn/vector.h"},
        "paragraph_starts.h": {"chunk_driver.h", "layout_unit.h", "litryn/vector.h"},
        "paragraph_starts.c": {"paragraph_starts.h"},
        "paragraph_reuse_internal.h": {"paragraph_optimizer_internal.h"},
        "paragraph_reuse.c": {
            "paragraph_reuse_internal.h",
            "paragraph_key.h",
            "paragraph_score.h",
            "hash_slot.h",
        },
        "paragraph_objects_internal.h": {"paragraph_reuse_internal.h"},
        "paragraph_walk.c": {"paragraph_objects_internal.h"},
        "paragraph_balance.c": {"paragraph_optimizer_internal.h"},
        "paragraph_candidates.c": {"paragraph_optimizer_internal.h", "typesetting_rows.h"},
        "paragraph_replay.c": {"paragraph_optimizer_internal.h"},
        "paragraph_plan_output.c": {"paragraph_optimizer_internal.h", "paragraph_score.h"},
        "paragraph_plan_read.c": {"paragraph_optimizer_internal.h"},
        "paragraph_regions.c": {"paragraph_optimizer_internal.h"},
        "paragraph_tables.c": {"paragraph_optimizer_internal.h"},
        "paragraph_region_store.c": {"paragraph_optimizer_internal.h", "paragraph_key.h"},
        "paragraph_bands.c": {"paragraph_optimizer_internal.h"},
        "paragraph_notes.c": {"paragraph_optimizer_internal.h"},
        "paragraph_objects.c": {"paragraph_objects_internal.h"},
        "paragraph_objects_walk.c": {"paragraph_objects_internal.h"},
        "paragraph_note_measurements.c": {"paragraph_reuse_internal.h"},
        "paragraph_key.h": {"typesetting.h", "litryn/vector.h"},
        "paragraph_key.c": {"paragraph_key.h", "hyphenation.h", "typesetting_rows.h"},
    }
    # The coordinator consumes copied core policy values only; configuration
    # acquisition remains at document preparation, never per candidate/glyph.
    if re.search(
        r"\blitryn_(?:document_config_collect|composition_resolve)\s*\(",
        (ROOT / "src/text_layout.c").read_text(),
    ):
        raise SystemExit("native coordinator acquired source configuration authority")
    for name, allowed in {
        "native_layout_inputs.c": {
            "native_layout_inputs.h",
            "native_policy.h",
            "text_object_place.h",
        },
        "native_layout_inputs.h": {"driver_rows.h", "native_presentation.h", "native_table_grid.h"},
        "native_tables.c": {
            "native_edit_order.h",
            "native_layout_inputs.h",
            "page_moves.h",
            "text_object_place.h",
        },
        "native_table_grid.c": {"native_table_grid.h"},
        "native_table_grid.h": {"layout_unit.h", "typography.h"},
    }.items():
        actual = {p.name for p in dependencies(ROOT / "app" / name)}
        if actual != allowed:
            raise SystemExit(f"unexpected host dependency in {name}: {actual ^ allowed}")
    for name, allowed in exact.items():
        path = ROOT / "src" / name
        actual = {
            str(p.relative_to(ROOT / "include")) if p.is_relative_to(ROOT / "include") else p.name
            for p in dependencies(path)
        }
        if actual != allowed:
            raise SystemExit(
                f"unexpected candidate-engine dependency in {name}: {actual ^ allowed}"
            )
    for path in [
        *known,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
    ]:
        direct = dependencies(path)
        for header, owners in helper_owners.items():
            if ROOT / "src" / header in direct and path.name not in owners:
                raise SystemExit(f"private candidate helper leaked into {path}")
    standard = {
        "paragraph_bands.c": {"string.h"},
        "paragraph_candidates.c": {"string.h"},
        "paragraph_note_measurements.c": {"string.h"},
        "paragraph_objects.c": {"string.h"},
        "paragraph_objects_walk.c": {"string.h"},
        "paragraph_plan_stage.c": {"stdint.h"},
        "paragraph_reuse.c": {"string.h"},
        "paragraph_starts.c": {"string.h"},
        "paragraph_tables.c": {"string.h"},
        "paragraph_walk.c": {"stdlib.h", "string.h"},
    }
    for name in (
        "paragraph_optimizer.c",
        "paragraph_optimizer_internal.c",
        "paragraph_optimizer_internal.h",
        "paragraph_fast.h",
        "paragraph_spacing.c",
        "paragraph_optimizer_fast.c",
        "paragraph_balance.c",
        "paragraph_candidates.c",
        "paragraph_replay.c",
        "paragraph_plan_output.c",
        "paragraph_plan_read.c",
        "paragraph_plan_stage.c",
        "paragraph_plan_stage.h",
        "paragraph_reuse_internal.h",
        "paragraph_starts.h",
        "paragraph_regions.c",
        "paragraph_tables.c",
        "paragraph_region_store.c",
        "paragraph_bands.c",
        "paragraph_notes.c",
        "paragraph_objects.c",
        "paragraph_objects_internal.h",
        "paragraph_objects_walk.c",
        "paragraph_note_measurements.c",
        "paragraph_reuse.c",
        "paragraph_starts.c",
        "paragraph_walk.c",
        "paragraph_score.c",
        "paragraph_score.h",
        "paragraph_search_oracle.c",
        "paragraph_search_oracle.h",
    ):
        includes = set(
            re.findall(r'^\s*#include\s*[<"]([^">]+)[">]', (ROOT / "src" / name).read_text(), re.M)
        )
        if includes != exact[name] | standard.get(name, set()):
            raise SystemExit(f"optimizer acquired external/runtime authority: {name}")
    for path in (ROOT / "src").glob("*.c"):
        text = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
        if (
            re.search(r"struct\s+litryn_compose_prefix\s*\{", text)
            and path.name != "line_compose_internal.c"
        ):
            raise SystemExit(f"prefix storage escaped composition ownership: {path}")
        if re.search(
            r"\blitryn_compose_(?:prefix_get_facts|prepared_can_reuse|prepared_index_clusters|prepared_clusters|prefix_clusters)\s*\(",
            text,
        ) and path.name not in {"line_compose_internal.c", "paragraph_optimizer_fast.c"}:
            raise SystemExit(f"compact prefix facts leaked outside interactive composition: {path}")
    links = re.findall(r"target_link_libraries\(litryn_paragraph_optimizer\s+(.*?)\)", cmake, re.S)
    if len(links) != 1 or links[0].split() != ["PUBLIC", "litryn::hyphenation", "litryn::tracking"]:
        raise SystemExit("optimizer must depend only on hyphenation and tracking")
    print(
        "PASS: optimizer -> hyphenation + font expansion; private candidate/spacing engines, no reverse edge"
    )
    run([sys.executable, str(ROOT / "tools/png_provider.py"), "--audit"])
    hb_root = ROOT / "dependencies/harfbuzz"
    hb = json.loads((hb_root / "LITRYN_MANIFEST.json").read_text())
    if (hb["version"], hb["commit"], hb["local_modifications"]) != (
        "14.5.0",
        "863d3f7787c6df18d20e4535c5906bf3eb803bd5",
        [],
    ):
        raise SystemExit("HarfBuzz pin or unmodified snapshot claim changed")
    owned = {"LITRYN_MANIFEST.json", "LITRYN_PROVENANCE.md"}
    actual = {
        str(p.relative_to(hb_root)) for p in hb_root.rglob("*") if p.is_file() or p.is_symlink()
    } - owned
    if actual != set(hb["files"]):
        raise SystemExit("HarfBuzz snapshot file set changed")
    for name, record in hb["files"].items():
        p = hb_root / name
        if "symlink" in record:
            valid = p.is_symlink() and str(p.readlink()) == record["symlink"]
        else:
            valid = (
                not p.is_symlink()
                and hashlib.sha256(p.read_bytes()).hexdigest() == record["sha256"]
            )
        if not valid:
            raise SystemExit(f"HarfBuzz upstream bytes changed: {name}")
    if '"harfbuzz=14.5.0"' not in cmake or 'set(LITRYN_HARFBUZZ_PROVIDER "vendored"' not in cmake:
        raise SystemExit("exact HarfBuzz provider policy changed")
    for path in (ROOT / "src").glob("*.[ch]"):
        if path.name not in {
            "typesetting_harfbuzz.c",
            "font_opentype.c",
            "font_outline.c",
            "font_opentype_internal.h",
            "text_svg.c",
            "text_svg_internal.h",
            "text_svg_pdf.c",
            "text_svg_pdf_fonts.c",
            "text_svg_pdf_order.c",
            "text_svg_publication.c",
            "text_svg_web_fonts.c",
        } and re.search(r"\bhb_\w+\s*\(", path.read_text()):
            raise SystemExit(f"HarfBuzz calls outside adapter: {path}")
    # Only approved test adapters may access backend headers; generic test inputs
    # remain available without those conditional includes.
    hb_tests = {
        "harfbuzz_trace.h",
        "harfbuzz_trace.c",
        "test_typesetting_harfbuzz.c",
        "test_line_reconstruct.c",
        "test_line_discretionary.c",
        "test_line_compose.c",
        "test_paragraph_optimizer.c",
        "test_font_expansion.c",
        "test_margin_protrusion.c",
        "test_tracking.c",
        "test_line_geometry.c",
        "test_glyph_geometry.c",
    }
    for path in (ROOT / "tests").rglob("*.[ch]"):
        if (
            re.search(r'#include\s*[<"](?:hb[^">]*|harfbuzz_trace)\.h[">]', path.read_text())
            and path.name not in hb_tests
        ):
            raise SystemExit(f"HarfBuzz header outside approved test: {path}")
    print(
        f"PASS: exact unmodified HarfBuzz 14.5.0 snapshot ({len(actual)} files); optional provider boundary"
    )
    manifest = json.loads((ROOT / "dependencies/sheenbidi/manifest.json").read_text())
    if (manifest["version"], manifest["commit"], manifest["unicode"]) != (
        "3.0.0",
        "cfe430e7375a7845b679adae9d51dac6deaa8858",
        "18.0.0",
    ):
        raise SystemExit("SheenBidi pin changed outside coordinated Unicode migration")
    for name, digest in manifest["sha256"].items():
        if (
            hashlib.sha256((ROOT / "dependencies/sheenbidi" / name).read_bytes()).hexdigest()
            != digest
        ):
            raise SystemExit(f"pinned SheenBidi bytes changed: {name}")
    if manifest.get("litryn_patch") != "unicode-18.0.0" or manifest.get("uax9_revision") != 52:
        raise SystemExit("missing coordinated SheenBidi Unicode 18 patch identity")
    run([sys.executable, "tests/unicode/audit.py"])
    print("PASS: optional typesetting/backend graph and pinned SheenBidi bytes")
    print("PASS: text itemization depends downward on typography/authored/source/UTF-8")
    print("PASS: typography depends downward on quantity, authored/source queries and UTF-8")
    print("PASS: quantity runtime depends only on authored/source queries and allocation storage")
    edit_module_check(dependencies, reachable)
    reuse_module_check(dependencies, reachable)
    display_storage_check()
    print(f"PASS: {len(paths)} header dependency graphs and core/editing/host boundaries")
    editor_architecture_check()
    file_size_check()
    journey_list_check()
    current_state_check()
    run([sys.executable, "tools/dead_code.py"])


# The longest a C, JavaScript or TypeScript file may be (DEVELOPMENT "File sizes"): a test file
# under tests/ the second, any other source the first.
FILE_SIZE_CEILINGS = (6000, 10000)
FILE_SIZE_BASELINE = ROOT / "tools/file-size-baseline.json"


def file_size_check() -> None:
    """No source grows past its ceiling. A file already past it is listed in the baseline with the
    lines it may reach until it is split; the entry only falls, and goes once the file is back under
    the ceiling, so a split file never grows back."""
    baseline = json.loads(FILE_SIZE_BASELINE.read_text())["files"]
    names = subprocess.run(
        ["git", "ls-files", "-z", "*.c", "*.h", "*.js", "*.mjs", "*.ts"],
        cwd=ROOT,
        check=True,
        text=True,
        stdout=subprocess.PIPE,
    ).stdout.split("\0")
    problems = []
    measured = 0
    for name in sorted(n for n in names if n and not n.startswith("dependencies/")):
        if name in FORMAT_GENERATED:
            continue
        measured += 1
        ceiling = FILE_SIZE_CEILINGS[name.startswith("tests/")]
        lines = (ROOT / name).read_bytes().count(b"\n")
        allowed = baseline.get(name)
        if allowed is None:
            if lines > ceiling:
                problems.append(f"{name}: {lines} lines, over the {ceiling}-line ceiling; split it")
        elif lines <= ceiling:
            problems.append(f"{name}: {lines} lines, under the ceiling; remove its baseline entry")
        elif lines > allowed:
            problems.append(f"{name}: {lines} lines, past its baseline's {allowed}; split it")
        elif allowed - lines > 2000:
            problems.append(f"{name}: {lines} lines; lower its baseline from {allowed}")
    for name in sorted(set(baseline) - {n for n in names if n}):
        problems.append(f"{name}: in the size baseline but not in the tree; remove its entry")
    if problems:
        raise SystemExit("file sizes (tools/file-size-baseline.json):\n  " + "\n  ".join(problems))
    print(f"PASS: {measured} C, JavaScript and TypeScript files within their line ceilings")


def every_unit_tree(build_root: Path, jobs: int) -> Path:
    """A GCC Release tree that builds every C link unit, with its compilation database."""
    tree = build_root / "dead"
    configure(
        tree,
        compiler="gcc",
        build_type="Release",
        extra=publication_options()
        + [
            "-DLITRYN_BUILD_TESTS=ON",
            "-DLITRYN_BUILD_BENCHMARKS=ON",
            "-DLITRYN_BUILD_LEX_DUMP=ON",
            "-DLITRYN_BUILD_PARSE_DUMP=ON",
            "-DLITRYN_BUILD_UNICODE_PROBE=ON",
        ],
    )
    build(tree, jobs)
    return tree


def dead_check(build_root: Path, jobs: int) -> None:
    """Nothing unused: the source checks plus every C link unit of a tree that builds them all."""
    tree = every_unit_tree(build_root, jobs)
    run([sys.executable, "tools/dead_code.py", "--build", str(tree)])
    # The only gated tree that builds the token and syntax dumps runs their tests.
    run_tests(
        [
            require("ctest"),
            "--test-dir",
            str(tree),
            "-R",
            r"^litryn\.(lex|parse)_dump$",
            "--output-on-failure",
            "--no-tests=error",
        ]
    )


def current_state_check() -> None:
    """Code, tests and contracts cite current contracts, never development history, the
    documents' check of editor names passes what the editor shows and fails what it does not, and
    LANGUAGE's drift checks fail the drift each names."""
    run([sys.executable, "tools/test_current_state.py"])
    run([sys.executable, "tools/test_check_docs.py"])
    run([sys.executable, "tools/test_spec_checks.py"])
    run([sys.executable, "tools/current_state.py"])


# The editor's vendored npm release files (apps/editor/vendored.mjs pins the same archives).
EDITOR_VENDORED = {
    "lucide": "sha512-/FfzdRThAPnDVMk643pzENqYUnxudEON/fyOdh31ZiPiw/seE9VoYeIJPRDTCLDNtnF+5pK6CNwf6IkQMfrJ5w==",
    "inter": "sha512-RofMylZmjlJEfELXeNHFWBRcSs75rGU/6bV2S2jfnvv/3rPXPGe0LgUJTklcHZ9lM4OZmAVFhcJPnACfb91A3g==",
    "jetbrains-mono": "sha512-fqDfB5I9f1p1TV486aUgB9t8zP84P0O1FtQR5Ol9vjwPy+S+EIGlVYm1cvj2W5shcZMTg2nZFdVMoH5wFu8a1A==",
}


def editor_vendored_check() -> None:
    """The editor's icons and interface faces are unmodified files of their pinned archives."""
    for name, integrity in EDITOR_VENDORED.items():
        directory = ROOT / "dependencies" / name
        manifest = json.loads((directory / "LITRYN_VENDORED.json").read_text())
        if manifest["integrity"] != integrity:
            raise SystemExit(f"unexpected {name} pin")
        retained = {
            p.relative_to(directory).as_posix() for p in directory.rglob("*") if p.is_file()
        }
        expected = set(manifest["files"]) | {"LITRYN_VENDORED.json", "LITRYN.md"}
        if retained != expected:
            raise SystemExit(f"unexpected {name} retained inventory: {retained ^ expected}")
        for file, record in manifest["files"].items():
            if hashlib.sha256((directory / file).read_bytes()).hexdigest() != record["sha256"]:
                raise SystemExit(f"modified {name} upstream file: {file}")
    print("PASS: the editor's vendored icons and faces match their pinned archives")


def editor_architecture_check() -> None:
    """The editor app's layers, DOM access, sizes and styles (docs/EDITOR_APP.md, Enforcement)."""
    editor_vendored_check()
    if not (ROOT / "apps/editor/node_modules/esbuild").exists():
        print("UNRUN editor architecture check: install apps/editor dependencies", flush=True)
        return
    run([require("node"), "tools/editor_architecture.mjs"])
    print("PASS: editor app layers, DOM access, sizes and styles against their baseline")
    run([require("node"), "tools/editor_icons.mjs"])


def edit_module_check(dependencies, reachable) -> None:
    """Check actual planner call direction and ownership, beyond acyclic includes."""
    names = {
        **{part: f"authored_edit_{part}.c" for part in ("context", "text", "places")},
        "format-writer": "edit_format_write.c",
    }
    allowed = {
        "places": {"context"},
        "format-writer": {"context"},
        "text": {"context"},
        "context": set(),
    }
    implementation = {ROOT / "src" / name for name in names.values()}
    headers = {ROOT / "src/authored_edit_context.h"}
    for path in [
        *reachable,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
        *(ROOT / "tests").rglob("*.c"),
    ]:
        direct = dependencies(path)
        closure = direct | set().union(*(reachable[p] for p in direct))
        if closure & headers and path not in implementation | headers:
            raise SystemExit(f"editing operation-local layout leaked to {path}")
    texts = {part: (ROOT / "src" / name).read_text() for part, name in names.items()}
    texts = {
        part: re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S) for part, text in texts.items()
    }
    function = re.compile(r"^(?:static\s+)?[\w\s*]+?\b(\w+)\([^;{}]*\)\n\{", re.M)
    owners = {match[1]: part for part, text in texts.items() for match in function.finditer(text)}
    for part, text in texts.items():
        for called in re.findall(r"\b(\w+)\s*\(", text):
            target = owners.get(called)
            if target is not None and target != part and target not in allowed[part]:
                raise SystemExit(
                    f"editing call direction: {names[part]} -> {names[target]} ({called})"
                )
        if re.search(
            r"\blitryn_(?:source_apply\w*|authored_update\w*|authored_\w*plan_apply)\s*\(",
            text,
        ):
            raise SystemExit(f"semantic planner commits/publishes state: {names[part]}")
    if re.search(r"\blitryn_(?:general_edit_\w*plan|format_text_write)\s*\(", texts["context"]):
        raise SystemExit("current context constructs or mutates a plan")
    print("PASS: editing context, text, call direction and publication boundaries")


def reuse_module_check(dependencies, reachable) -> None:
    """Protect representation ownership and concrete call direction, not just includes.

    These are guardrails for the current C modules, not a C alias/dataflow analyzer.
    Review still has to follow borrowed aliases and failure/publication ownership.
    """
    names = {
        "coordinator": "authored_reuse.c",
        **{
            part: f"authored_reuse_{part}.c"
            for part in ("store", "sequence", "import", "query", "changes", "check", "book")
        },
    }
    allowed = {
        "coordinator": {"store", "sequence", "import", "query", "changes", "check"},
        "store": {"sequence"},
        # Import builds a story body's sequence (a leaf module) as it imports the body.
        "import": {"store", "query", "sequence"},
        "query": {"sequence"},
        "changes": {"sequence", "query"},
        "sequence": set(),
        "check": {"store", "sequence", "query"},
        # A book's view is made over the edited file's result, as the coordinator stored it.
        "book": {"coordinator", "store", "sequence", "import", "query"},
    }
    private = ROOT / "src/authored_reuse_private.h"
    implementation = {ROOT / "src" / name for name in names.values()}
    headers = {
        ROOT / "src" / f"authored_reuse_{part}.h"
        for part in ("private", "store", "sequence", "import", "query", "changes")
    }
    for path in [
        *reachable,
        *(ROOT / "src").glob("*.c"),
        *(ROOT / "app").glob("*.c"),
        *(ROOT / "cli").glob("*.c"),
        *(ROOT / "tests").rglob("*.c"),
    ]:
        direct = dependencies(path)
        closure = direct | set().union(*(reachable[p] for p in direct))
        if private in closure and path not in implementation | headers:
            raise SystemExit(f"reusable mutable representation leaked to {path}")
    # Find real definitions and calls, including multiline/pointer return signatures.
    texts = {part: (ROOT / "src" / name).read_text() for part, name in names.items()}
    texts = {
        part: re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S) for part, text in texts.items()
    }
    function = re.compile(r"^(?:static\s+)?[\w\s*]+?\b(\w+)\([^;{}]*\)\n\{", re.M)
    owners = {match[1]: part for part, text in texts.items() for match in function.finditer(text)}
    for part, text in texts.items():
        for called in re.findall(r"\b(\w+)\s*\(", text):
            target = owners.get(called)
            if target is not None and target != part and target not in allowed[part]:
                raise SystemExit(
                    f"reusable call direction: {names[part]} -> {names[target]} ({called})"
                )
    # Cold corruption hooks are the only permitted exception to published immutability.
    # Query adaptation may copy output values but may never assign through a storage alias.
    storage_write = r"\b(?:reuse|view|node|page|domain|rope)(?:->\w+|\.\w+|\[[^]\n]*\])+\s*(?:[+*/%&|^-]?=(?!=)|\+\+|--)"
    if re.search(storage_write, texts["query"]):
        raise SystemExit("reusable query writes through a storage alias")
    for part in ("sequence", "import", "query"):
        if re.search(r"\*out_result\s*=(?!=)", texts[part]):
            raise SystemExit(f"{names[part]} publishes an authored result")
    for path in (ROOT / "src/authored.c", ROOT / "src/authored_lower.c"):
        # Public query/check dispatch in authored.c is legitimate; the flat builder
        # and lowerer must not import persistent construction primitives.
        if re.search(r"\blitryn_reuse_(?:store|sequence|import)_\w+\s*\(", path.read_text()):
            raise SystemExit(f"canonical oracle depends on reusable construction: {path}")
    print("PASS: reusable representation, call direction, query and publication boundaries")


# A display's page and page record arrays are its own storage. Every other
# file reads them through litryn_text_display_page_at, _records_at and _rule_at. The merged view
# (text_svg_publication.c) is built from those arrays.
DISPLAY_STORAGE = re.compile(r"\b(?:page_store|record_store)\b")
DISPLAY_STORAGE_OWNERS = {"src/text_svg_publication.c"}


def display_storage_check() -> None:
    readers = set()
    for path in sorted(
        p for d in ("src", "app", "cli", "include", "tests") for p in (ROOT / d).rglob("*.[ch]")
    ):
        name = path.relative_to(ROOT).as_posix()
        if name.startswith("src/text_display") or name in DISPLAY_STORAGE_OWNERS:
            continue
        if DISPLAY_STORAGE.search(re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)):
            readers.add(name)
    if readers:
        raise SystemExit(
            "read a display's pages, records and rules through its accessors: "
            + ", ".join(sorted(readers))
        )
    print("PASS: display storage read only through its accessors")


def header_check(compiler: str, build_root: Path, private: bool = False) -> None:
    cc = require(compiler)
    headers = sorted((ROOT / "include" / "litryn").glob("*.h"))
    if private:
        headers += sorted((ROOT / "src").glob("*.h"))
        headers += sorted((ROOT / "app").glob("*.h"))
        headers += sorted((ROOT / "cli").glob("*.h"))
    if not headers:
        raise SystemExit("no headers found")
    build_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="header-check-", dir=build_root) as scratch:
        source = Path(scratch) / "header.c"
        for header in headers:
            name = header.relative_to(ROOT).as_posix()
            source.write_text(
                f'#include "{name}"\nint main(void) {{ return 0; }}\n',
                encoding="utf-8",
                newline="\n",
            )
            # The SVG writer's private helpers call the pinned provider inline.
            provider = (
                ["-I", str(ROOT / "dependencies/harfbuzz/src")]
                if name == "src/text_svg_internal.h"
                else []
            )
            run(
                [
                    cc,
                    "-std=c17",
                    "-Wall",
                    "-Wextra",
                    "-Wpedantic",
                    "-Werror",
                    "-I",
                    str(ROOT),
                    "-I",
                    str(ROOT / "include"),
                    "-I",
                    str(ROOT / "src"),
                    "-I",
                    str(ROOT / "app"),
                    "-I",
                    str(ROOT / "cli"),
                    *provider,
                    "-fsyntax-only",
                    str(source),
                ]
            )


def focused(
    profile: str, build_dir: Path, compiler: str, jobs: int, inspection_assets: Path | None = None
) -> None:
    extra = validation_options(benchmarks=profile == "benchmark")
    if inspection_assets is not None:
        extra.append(f"-DLITRYN_INSPECTION_ASSETS={inspection_assets.resolve()}")
    if profile == "luajit":
        extra.append("-DLITRYN_BUILD_LUAJIT=ON")
    if profile == "hyphenation":
        extra.append("-DLITRYN_BUILD_HYPHENATION_LIANG=OFF")
    if profile == "hyphenation_liang":
        module_check()
        run([sys.executable, str(ROOT / "tools/compile_hyphenation.py"), "--check"])
        run([sys.executable, str(ROOT / "tools/test_compile_hyphenation.py")])
        run([sys.executable, str(ROOT / "tools/compile_line_dictionary.py"), "--check"])
    if profile == "native_publication":
        extra = publication_options() + [
            arg for arg in extra if not arg.startswith("-DLITRYN_PROFILE=")
        ]
    if profile == "harfbuzz":
        extra += [
            "-DLITRYN_BUILD_HARFBUZZ_ADAPTER=ON",
            "-DLITRYN_HARFBUZZ_PROVIDER=vendored",
            "-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE",
        ]
    configure(build_dir, compiler=compiler, build_type="Debug", extra=extra)
    build(build_dir, jobs)
    test(build_dir, profile, jobs)


def library_profiles() -> list[str]:
    contract = (ROOT / "cmake/Profiles.cmake").read_text()
    names = re.search(r"set\(litryn_profiles\s+([^)]*)\)", contract)[1].split()
    return [name for name in names if name in {"core", "editing"} or name.endswith("-library")]


def libraries(build_root: Path, jobs: int) -> None:
    for profile in library_profiles():
        directory = build_root / profile
        configure(
            directory,
            compiler="gcc",
            build_type="Release",
            extra=[
                f"-DLITRYN_PROFILE={profile}",
                "-DCMAKE_CXX_COMPILER=litryn-cxx-must-not-be-required",
                "-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE",
                "-DCMAKE_DISABLE_FIND_PACKAGE_Python3=TRUE",
            ],
        )
        build(directory, jobs)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 1))
    parser.add_argument("--build-root", type=Path, default=DEFAULT_BUILD_ROOT)
    parser.add_argument(
        "--evidence-dir",
        type=Path,
        help="new directory for identity, command logs and outcomes; never overwrites",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    for profile in PROFILE_LABELS:
        p = sub.add_parser(profile, help=f"configure Debug and run {profile} tests")
        p.add_argument("--compiler", default=os.environ.get("CC", "gcc"))
        p.add_argument("--build-dir", type=Path)
        if profile in {"text_display", "native_publication"}:
            p.add_argument("--inspection-assets", type=Path)

    p_pre = sub.add_parser(
        "prerequisites", help="check prerequisites without building or installing"
    )
    p_pre.add_argument(
        "selection", choices=["core", "native", "editor-app", "inspection-wasm", "wasm", "harfbuzz"]
    )
    p_pre.add_argument("--lane", choices=["gcc-debug", "gcc-release", "clang-release"])
    p_pre.add_argument("--compiler")
    p_pre.add_argument("--suite", choices=["unit", "smoke", "full"])
    p_pre.add_argument("--browser", choices=["google-chrome", "firefox", "both"])
    p_pre.add_argument("--provider", choices=["vendored", "system"])
    p_pre.add_argument(
        "--json", action="store_true", help="write the same report as JSON to stdout"
    )

    p_native = sub.add_parser("native", help="run GCC Debug/Release and Clang Release native gates")
    p_native.add_argument("--lane", choices=["gcc-debug", "gcc-release", "clang-release"])
    sub.add_parser(
        "libraries", help="build supported C-only library profiles without optional discovery"
    )
    sub.add_parser("sanitizer", help="run the native profile with Clang ASan/UBSan")
    sub.add_parser("wasm", help="build the root native profile with Emscripten and run all CTests")
    p_app = sub.add_parser("editor-app", help="build matching assets and run ordinary app checks")
    p_app.add_argument("--suite", choices=["unit", "smoke", "full"], default="smoke")
    p_app.add_argument("--browser", choices=["google-chrome", "firefox", "both"], default="both")
    p_local = sub.add_parser(
        "editor-browser", help="build and test the browser-owned C/Lua 5.1 editor"
    )
    p_local.add_argument("--browser", choices=["google-chrome", "firefox", "both"], default="both")
    sub.add_parser("luajit-native", help="run the optional pinned runtime GCC/Clang matrix")
    p_changed = sub.add_parser("changed", help="run source-tree checks for changed files")
    p_changed.add_argument("--base")
    sub.add_parser("modules", help="check module dependency boundaries")
    sub.add_parser("dead", help="build every C link unit and find code nothing uses")
    sub.add_parser(
        "memory-compare",
        help="find byte comparisons of records whose padding lets equal values differ",
    )
    sub.add_parser("current-state", help="check that nothing cites development history")
    sub.add_parser("format", help="check C, JavaScript/TypeScript and Python formatting")
    p_headers = sub.add_parser("headers", help="compile every public header standalone")
    p_headers.add_argument("--compiler", default=os.environ.get("CC", "gcc"))
    p_headers.add_argument(
        "--private",
        action="store_true",
        help="also compile private core and host headers standalone",
    )
    args = parser.parse_args()
    if args.command == "prerequisites":
        if args.evidence_dir is not None:
            parser.error("prerequisites rejects --evidence-dir; redirect stdout instead")
        for option, selection in [
            ("lane", "native"),
            ("compiler", "core"),
            ("suite", "editor-app"),
            ("browser", "editor-app"),
            ("provider", "harfbuzz"),
        ]:
            if getattr(args, option) is not None and args.selection != selection:
                parser.error(f"--{option} is only supported with prerequisites {selection}")
        if args.selection == "editor-app":
            args.suite = args.suite or "smoke"
            args.browser = args.browser or "both"
            if args.suite == "full" and args.browser != "both":
                parser.error("full acceptance requires both browsers")
        if args.selection == "harfbuzz":
            args.provider = args.provider or "vendored"
    return args


def main() -> int:
    global EVIDENCE
    args = parse_args()
    if args.jobs < 1:
        raise SystemExit("--jobs must be positive")
    if args.command == "prerequisites":
        from prerequisites import collect, render

        report = collect(ROOT, args)
        print(json.dumps(report, indent=2) if args.json else render(report))
        return report["exitCode"]
    if args.evidence_dir is not None:
        EVIDENCE = Evidence(args.evidence_dir.resolve(), ROOT, vars(args))
    try:
        execute(args)
    except BaseException as error:
        if EVIDENCE is not None:
            EVIDENCE.finish("failed", str(error))
        raise
    if EVIDENCE is not None:
        EVIDENCE.finish("passed")
    return 0


def execute(args: argparse.Namespace) -> None:
    build_root = args.build_root.resolve()
    if args.command in PROFILE_LABELS:
        build_dir = args.build_dir or (build_root / f"focused-{args.command}")
        focused(
            args.command,
            build_dir.resolve(),
            args.compiler,
            args.jobs,
            getattr(args, "inspection_assets", None),
        )
    elif args.command == "native":
        native(build_root, args.jobs, args.lane)
    elif args.command == "libraries":
        libraries(build_root, args.jobs)
    elif args.command == "sanitizer":
        sanitizer(build_root, args.jobs)
    elif args.command == "wasm":
        portable_wasm(build_root, args.jobs)
    elif args.command == "editor-app":
        editor_app(build_root, args.jobs, args.suite, args.browser)
    elif args.command == "editor-browser":
        editor_browser(build_root, args.jobs, args.browser)
    elif args.command == "luajit-native":
        luajit_native(build_root, args.jobs)
    elif args.command == "changed":
        changed(args.base)
    elif args.command == "headers":
        header_check(args.compiler, build_root, args.private)
    elif args.command == "modules":
        module_check()
    elif args.command == "dead":
        dead_check(build_root, args.jobs)
    elif args.command == "memory-compare":
        memory_compare_check(build_root, args.jobs)
    elif args.command == "current-state":
        current_state_check()
    elif args.command == "format":
        format_check()
    else:
        raise AssertionError(args.command)


if __name__ == "__main__":
    raise SystemExit(main())
