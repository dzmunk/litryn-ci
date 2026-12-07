#!/usr/bin/env python3
"""Validation infrastructure must fail closed and preserve failed attempts."""

import json
import contextlib
import io
import os
import fnmatch
import re
import shlex
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

import validate
import prerequisites
from validation_evidence import Evidence
from test_editor_ci_session import EditorCiSessionTests


class ValidationTests(unittest.TestCase):
    def test_ci_covers_supported_branch_families(self):
        workflow = (validate.ROOT / ".github/workflows/native-ci.yml").read_text()
        # Deliberately check this workflow's small flow-style filter, not YAML generally.
        match = re.search(r"^  push:\n    branches: \[([^\n]+)\]$", workflow, re.M)
        self.assertIsNotNone(match, "Keep the branch filter explicit and reviewable")
        patterns = [value.strip().strip('"') for value in match.group(1).split(",")]
        for branch in (
            "master",
            "cleanup/foundation-baseline",
            "edit/editor-prose-quality-performance",
            "fix/editor-settings-after-undo",
            "refactor/modular-architecture",
        ):
            self.assertTrue(
                any(fnmatch.fnmatchcase(branch, pattern) for pattern in patterns), branch
            )
        for event in ("pull_request", "workflow_dispatch"):
            self.assertRegex(workflow, rf"(?m)^  {event}:$")

    def test_local_editor_uses_real_wasm_and_both_browser_drivers(self):
        mkdtemp = tempfile.mkdtemp
        with (
            patch.object(validate, "module_check"),
            patch.object(validate, "build"),
            patch.object(validate, "configure") as configure,
            patch.object(validate, "require", side_effect=lambda name: name),
            patch.object(
                validate, "wasm_configuration", return_value={"emulator": ["node"]}
            ) as configuration,
            patch.object(validate, "test") as tests,
            patch.object(validate, "run") as run,
            patch.object(
                validate.tempfile,
                "mkdtemp",
                side_effect=lambda prefix, dir: (
                    "isolated/journeys"
                    if prefix == "journeys-"
                    else mkdtemp(prefix=prefix, dir=dir)
                ),
            ),
        ):
            validate.editor_browser(Path("isolated"), 2, "both")
            configuration.assert_called_once_with(Path("isolated/browser-engine"), "editor")
            tests.assert_called_once_with(
                Path("isolated/browser-engine"), "all", 2, wasm={"emulator": ["node"]}
            )
            commands = [call.args[0] for call in run.call_args_list]
            self.assertTrue(any("-DLITRYN_LUA_PROVIDER=lua51" in command for command in commands))
            self.assertTrue(
                any(
                    "--browser" in command and "apps/editor/build.mjs" in command
                    for command in commands
                )
            )
            self.assertEqual(
                [
                    command[-1]
                    for command in commands
                    if "tests/editor_local_browser.mjs" in command
                ],
                ["google-chrome", "firefox"],
            )
            # The running editor opens the capacity workloads on both routes in both browsers.
            self.assertEqual(
                [
                    (command[4], command[3])
                    for command in commands
                    if "tests/editor_capacity_browser.mjs" in command
                ],
                [
                    ("native", "google-chrome"),
                    ("wasm", "google-chrome"),
                    ("native", "firefox"),
                    ("wasm", "firefox"),
                ],
            )
            # The journeys that need the browser app run on its route in both browsers.
            for name in (
                "language_packs",
                "font_catalogue",
                "multilingual",
                "thai",
                "release_gone",
            ):
                self.assertEqual(
                    [
                        (command[3], command[4])
                        for command in commands
                        if f"tests/editor_{name}_browser.mjs" in command
                    ],
                    [("google-chrome", "wasm"), ("firefox", "wasm")],
                )
            configure.assert_called_once()
            sdk = [command for command in commands if "tests/publishing_sdk_browser.mjs" in command]
            self.assertEqual([command[-2] for command in sdk], ["google-chrome", "firefox"])
            self.assertTrue(all(command[-1] == "isolated/sdk-native-app" for command in sdk))
            self.assertTrue(
                all(command[2] == "isolated/sdk-native/litryn_editor_worker" for command in sdk)
            )

    def test_sanitizer_lane_holds_the_image_fuzz(self):
        inventory = {"tests": [{"name": "litryn.raster_png"}]}
        with (
            patch.object(validate, "configure"),
            patch.object(validate, "build"),
            patch.object(validate, "require", side_effect=lambda name: name),
            patch.object(
                validate.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, json.dumps(inventory)),
            ),
            patch.object(validate, "test") as tests,
        ):
            with self.assertRaisesRegex(SystemExit, "lacks litryn.image_fuzz"):
                validate.sanitizer(Path("unused"), 1)
            tests.assert_not_called()

    def test_empty_selection_is_an_error(self):
        with (
            patch.object(
                validate.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, '{"tests": []}'),
            ),
            patch.object(validate, "run") as execute,
        ):
            with self.assertRaisesRegex(SystemExit, "empty CTest selection"):
                validate.test(Path("unused"), "editor", 1)
            execute.assert_not_called()

    def test_focused_inventory_uses_execution_filter(self):
        with (
            patch.object(
                validate.subprocess,
                "run",
                return_value=subprocess.CompletedProcess([], 0, '{"tests": [{}]}'),
            ) as inventory,
            patch.object(validate, "run") as execute,
        ):
            validate.test(Path("unused"), "editor", 1)
            self.assertEqual(inventory.call_args.args[0][:-1], execute.call_args.args[0])
            self.assertEqual(execute.call_args.args[0][-2:], ["-L", "editor"])

    def test_ci_lanes_equal_local_native_matrix(self):
        with (
            patch.object(validate, "module_check"),
            patch.object(validate, "build"),
            patch.object(validate, "test"),
            patch.object(validate, "header_check"),
            patch.object(validate, "configure") as configure,
        ):
            validate.native(Path("build"), 2)
            matrix = configure.call_args_list[:]
            configure.reset_mock()
            for lane in ("gcc-debug", "gcc-release", "clang-release"):
                validate.native(Path("build"), 2, lane)
            self.assertEqual(configure.call_args_list, matrix)
            self.assertEqual(len(matrix), 3)

    def test_evidence_preserves_failure_and_rejects_overwrite(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            subprocess.run(["git", "init", "-q", str(root)], check=True)
            subprocess.run(
                [
                    "git",
                    "-C",
                    str(root),
                    "-c",
                    "user.name=Test",
                    "-c",
                    "user.email=test@example.invalid",
                    "-c",
                    "commit.gpgsign=false",
                    "commit",
                    "--allow-empty",
                    "-qm",
                    "fixture",
                ],
                check=True,
            )
            directory = root / "evidence"
            with patch("validation_evidence.shutil.which", return_value=None):
                evidence = Evidence(directory, root, {"command": "negative-control"})
                with self.assertRaises(FileExistsError):
                    Evidence(directory, root, {})
            with self.assertRaises(subprocess.CalledProcessError):
                evidence.run(
                    [sys.executable, "-c", "print('first failure'); raise SystemExit(7)"], cwd=root
                )
            evidence.finish("failed", "negative control")
            report = json.loads((directory / "report.json").read_text())
            self.assertEqual(report["status"], "failed")
            self.assertEqual(report["commands"][0]["exit"], 7)
            self.assertIn("first failure", (directory / "001.log").read_text())
            self.assertEqual(len(report["sourceSha256"]), 64)

    def test_acceptance_rejects_unknown_or_weakened_suites(self):
        for args in (
            ["--suite=empty"],
            ["--suite="],
            ["--browser="],
            ["--suite=unit", "--os-ime"],
            ["--suite=full", "--browser=firefox"],
        ):
            result = subprocess.run(
                ["node", "tests/editor_acceptance.mjs", *args],
                cwd=validate.ROOT,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertNotIn('"command":', result.stdout)


class ProviderEvidenceTests(unittest.TestCase):
    """Execute the three jobs' literal shell blocks, with the real driver/Evidence.

    Only provider work is replaced by a bounded child; hosted upload is not simulated.
    """

    stages = {
        "hyphenation-liang": ["hyphenation_liang", "paragraph_optimizer_fast"],
        "harfbuzz-vendored": ["modules", "harfbuzz"],
        "luajit": ["luajit-native"],
    }

    def job(self, name):
        workflow = (validate.ROOT / ".github/workflows/native-ci.yml").read_text()
        block = re.search(rf"^  {name}:\n.*?(?=^  [a-z][a-z-]*:\n|\Z)", workflow, re.M | re.S)[0]
        scripts = re.findall(r"^        run: \|\n((?:          .*\n|\n)+)", block, re.M)
        self.assertEqual(len(scripts), 1 + len(self.stages[name]))
        return block, ["\n".join(line[10:] for line in script.splitlines()) for script in scripts]

    def attempt(self, job, *, fail="", early=False):
        temporary = tempfile.TemporaryDirectory(prefix="litryn-provider-controls-")
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        subprocess.run(["git", "init", "-q", str(root)], check=True)
        subprocess.run(
            [
                "git",
                "-C",
                str(root),
                "-c",
                "user.name=Test",
                "-c",
                "user.email=test@example.invalid",
                "-c",
                "commit.gpgsign=false",
                "commit",
                "--allow-empty",
                "-qm",
                "fixture",
            ],
            check=True,
        )
        binary = root / "bin"
        binary.mkdir()
        child = binary / "python3"
        child.write_text(
            "#!"
            + sys.executable
            + "\n"
            + f"""
import json, os, pathlib, sys
if sys.argv[1:]==['--version']:
    print('Python fixture'); raise SystemExit(0)
sys.path.insert(0, {str(validate.ROOT / "tools")!r})
import validate, validation_evidence
root=pathlib.Path({str(root)!r})
args=sys.argv[1:]
with (root/'calls.jsonl').open('a') as f: f.write(json.dumps(args)+'\\n')
stage=args[-1]
if stage=={fail!r} and {early!r}:
    print('first failure before evidence initialization', flush=True)
    raise SystemExit(23)
validate.ROOT=root
validation_evidence.shutil.which=lambda tool: None
sys.argv=[args[1],*args[2:]]
def provider_work(options):
    build=options.build_root/stage
    (build/'CMakeFiles/1').mkdir(parents=True)
    (build/'Testing/Temporary').mkdir(parents=True)
    for path in ('CMakeCache.txt','compile_commands.json','CTestTestfile.cmake',
                 'CMakeFiles/CMakeConfigureLog.yaml','CMakeFiles/1/CMakeCCompiler.cmake',
                 'CMakeFiles/1/CMakeCXXCompiler.cmake','CMakeFiles/1/CMakeSystem.cmake',
                 'Testing/Temporary/LastTest.log','Testing/Temporary/LastTestsFailed.log'):
        (build/path).write_text('fixture metadata')
    validate.run([sys.executable,'-c',"print("+repr("first child result: "+stage)+"); raise SystemExit("+str(17 if stage=={fail!r} else 0)+")"],cwd=root)
validate.execute=provider_work
raise SystemExit(validate.main())
"""
        )
        child.chmod(0o755)
        block, scripts = self.job(job)
        env = {
            **os.environ,
            "RUNNER_TEMP": str(root / "runner"),
            "PATH": str(binary) + os.pathsep + os.environ["PATH"],
            "PYTHONDONTWRITEBYTECODE": "1",
        }
        results = []
        for script in scripts:
            # Later ordinary steps run only after success; the job has no if/continue overrides.
            result = subprocess.run(
                ["bash", "-e", "-o", "pipefail", "-c", script],
                cwd=root,
                env=env,
                capture_output=True,
                text=True,
                timeout=30,
            )
            results.append(result)
            if result.returncode:
                break
        calls = [json.loads(line) for line in (root / "calls.jsonl").read_text().splitlines()]
        return root, block, calls, results

    def test_commands_paths_and_retained_artifacts(self):
        for job, stages in self.stages.items():
            with self.subTest(job=job):
                root, block, calls, results = self.attempt(job)
                self.assertTrue(all(r.returncode == 0 for r in results), results[-1].stderr)
                self.assertEqual([c[-1] for c in calls], stages)
                base = root / "runner" / f"litryn-{job}"
                self.assertTrue((base / "logs/context.log").is_file())
                for call, stage in zip(calls, stages):
                    expected = ["-B", "tools/validate.py"]
                    if stage != "modules":
                        expected += ["--jobs", "2"]
                    expected += [
                        "--build-root",
                        str(base / "build"),
                        "--evidence-dir",
                        str(base / "evidence" / stage),
                        stage,
                    ]
                    self.assertEqual(call, expected)
                    evidence = base / "evidence" / stage
                    report = json.loads((evidence / "report.json").read_text())
                    self.assertEqual(report["status"], "passed")
                    self.assertEqual(report["options"]["command"], stage)
                    self.assertIn("first child result", (evidence / "001.log").read_text())
                    self.assertIn(
                        "first child result", (base / "logs" / f"{stage}.log").read_text()
                    )
                upload = block.split("uses: actions/upload-artifact@v4")[1]
                self.assertIn("if: always()\n        uses: actions/upload-artifact@v4", block)
                self.assertIn(f"name: {job}-${{{{ github.run_attempt }}}}", upload)
                self.assertIn("if-no-files-found: error", upload)
                paths = re.search(r"          path: \|\n((?:            .*\n)+)", upload)[1]
                patterns = [
                    line.strip().replace("${{ runner.temp }}", str(root / "runner"))
                    for line in paths.splitlines()
                ]
                expected = [str(base / "logs"), str(base / "evidence")] + [
                    str(base / "build" / p)
                    for p in (
                        "**/CMakeCache.txt",
                        "**/compile_commands.json",
                        "**/CTestTestfile.cmake",
                        "**/CMakeFiles/CMakeConfigureLog.yaml",
                        "**/CMakeFiles/*/CMakeCCompiler.cmake",
                        "**/CMakeFiles/*/CMakeCXXCompiler.cmake",
                        "**/CMakeFiles/*/CMakeSystem.cmake",
                        "**/Testing/Temporary/*.log",
                    )
                ]
                self.assertEqual(patterns, expected)
                for file in (base / "build").rglob("*"):
                    if file.is_file():
                        self.assertTrue(
                            any(fnmatch.fnmatchcase(str(file), p) for p in patterns), file
                        )
                self.assertIn("runs-on: ubuntu-latest", block)
                self.assertEqual(
                    re.findall(r"^    if: (.+)$", block, re.M),
                    [
                        "${{ always() && !(needs.ci-selection.result == 'success' && needs.ci-selection.outputs.mode == 'docs-only') }}"
                    ],
                )
                self.assertEqual(re.findall(r"^        if: (.+)$", block, re.M), ["always()"])
                self.assertEqual(block.count("if:"), 2)  # Job selection plus always-upload only.
                self.assertNotIn("continue-on-error", block)
                self.assertEqual(block.count("shell: bash"), len(results))

    def test_each_failure_stops_dependents_and_keeps_original_evidence(self):
        for job, stages in self.stages.items():
            for stage in stages:
                with self.subTest(job=job, stage=stage):
                    root, _, calls, results = self.attempt(job, fail=stage)
                    self.assertNotEqual(results[-1].returncode, 0)
                    self.assertEqual([c[-1] for c in calls], stages[: stages.index(stage) + 1])
                    base = root / "runner" / f"litryn-{job}"
                    report = json.loads((base / "evidence" / stage / "report.json").read_text())
                    self.assertEqual(report["status"], "failed")
                    self.assertEqual(report["commands"][0]["exit"], 17)
                    first = (base / "evidence" / stage / "001.log").read_text()
                    self.assertIn(f"first child result: {stage}", first)
                    self.assertIn(first.strip(), (base / "logs" / f"{stage}.log").read_text())
                    for later in stages[stages.index(stage) + 1 :]:
                        self.assertFalse((base / "evidence" / later).exists())
                        self.assertFalse((base / "logs" / f"{later}.log").exists())

    def test_failure_before_evidence_still_has_context_and_stage_log(self):
        root, _, calls, results = self.attempt(
            "hyphenation-liang", fail="hyphenation_liang", early=True
        )
        self.assertEqual(results[-1].returncode, 23)
        self.assertEqual(len(calls), 1)
        base = root / "runner/litryn-hyphenation-liang"
        self.assertTrue((base / "logs/context.log").is_file())
        self.assertIn(
            "first failure before evidence initialization",
            (base / "logs/hyphenation_liang.log").read_text(),
        )
        self.assertFalse((base / "evidence").exists())


class PortableWasmTests(unittest.TestCase):
    """Actual CLI with disposable tool doubles; real SDK acceptance is separate."""

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="litryn-wasm-controls-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.bin = self.root / "sdk"
        self.bin.mkdir()
        self.log = self.root / "calls.jsonl"
        self.mode = self.root / "mode"
        self.mode.write_text("ok")
        script = r"""#!/usr/bin/python3
import json, os, pathlib, subprocess, sys
p=pathlib.Path(__file__).resolve().parent
name=pathlib.Path(sys.argv[0]).name
args=sys.argv[1:]
mode=(p.parent/'mode').read_text()
with (p.parent/'calls.jsonl').open('a') as f:f.write(json.dumps([name,*args])+'\n')
if args==['--version']:
    if name=='sdk-node' and mode=='bad-runtime':print('Python 3.14.4');raise SystemExit(0)
    print('emcc (Emscripten) 6.0.9' if name=='emcc' else 'v24.19.0' if name=='sdk-node' else 'v24.18.0' if name=='node' else name+' 4.2.3')
    raise SystemExit(0)
if name=='emcmake':
    raise SystemExit(subprocess.run(args).returncode)
if name=='cmake' and '-S' in args:
    if mode=='configure-failure':raise SystemExit(31)
    b=pathlib.Path(args[args.index('-B')+1]);b.mkdir(parents=True)
    native=mode=='native'
    (b/'CMakeCache.txt').write_text('EMSCRIPTEN:INTERNAL='+('0' if native else '1')+'\nLITRYN_PROFILE:STRING=native\nLITRYN_BUILD_TESTS:BOOL=ON\nCMAKE_BUILD_TYPE:STRING=Debug\nCMAKE_TOOLCHAIN_FILE:FILEPATH='+str(p/'Emscripten.cmake')+'\nCMAKE_CROSSCOMPILING_EMULATOR:STRING='+str(p/'sdk-node')+'\n')
    c=b/'CMakeFiles/4.2.3';c.mkdir(parents=True)
    (c/'CMakeSystem.cmake').write_text('set(CMAKE_SYSTEM_NAME "'+('Linux' if native else 'Emscripten')+'")\nset(CMAKE_CROSSCOMPILING "TRUE")\n')
    (c/'CMakeCCompiler.cmake').write_text('set(CMAKE_C_COMPILER "'+str(p/'emcc')+'")\n')
    if mode=='missing-runtime':(p/'sdk-node').unlink()
    raise SystemExit(0)
if name=='cmake' and '--build' in args:
    if mode=='build-failure':raise SystemExit(32)
    b=pathlib.Path(args[args.index('--build')+1])
    for n in ['alpha','beta']:
        (b/(n+'.js')).write_text('compiled test fixture')
        (b/(n+'.wasm')).write_bytes(b'not wasm' if mode=='native-output' else b'\x00asm\x01\x00\x00\x00')
    if mode=='missing-output':(b/'beta.js').unlink()
    raise SystemExit(0)
if name=='ctest':
    b=pathlib.Path(args[args.index('--test-dir')+1])
    commands=[[str(p/'sdk-node'),str(b/(n+'.js'))] for n in ['alpha','beta']]
    if mode=='wrong-runtime':commands[1][0]=str(p/'node')
    tests=[{'name':n,'command':c,'properties':[]} for n,c in zip(['alpha','beta'],commands)]
    if mode=='disabled':tests[1]['properties']=[{'name':'DISABLED','value':True}]
    if '--show-only=json-v1' in args:
        print(json.dumps({'tests':[] if mode=='empty' else tests}));raise SystemExit(0)
    if mode=='ctest-failure':print('first test failure');raise SystemExit(33)
    for c in commands:
        subprocess.run(c,check=True)
    print('100% tests passed, 0 tests failed out of 2');raise SystemExit(0)
if name=='sdk-node' and len(args)==1 and args[0].endswith('.js'):raise SystemExit(0)
raise SystemExit('unexpected fixture invocation: '+repr([name,*args]))
"""
        # Keep Python escapes in the generated executable, not literal backslashes in module bytes.
        script = script.replace(
            "b'\\\\x00asm\\\\x01\\\\x00\\\\x00\\\\x00'", "b'\\x00asm\\x01\\x00\\x00\\x00'"
        )
        for name in ("cmake", "ctest", "emcmake", "emcc", "node", "sdk-node", "make", "ninja"):
            file = self.bin / name
            file.write_text(script)
            file.chmod(0o755)
        for name in ("clang", "bin/wasm-opt"):
            file = self.bin / name
            file.parent.mkdir(exist_ok=True)
            file.write_text("fixture")
            file.chmod(0o755)
        (self.bin / "emscripten-version.txt").write_text("6.0.9")
        config = self.root / ".emscripten"
        config.write_text(
            f"LLVM_ROOT = {str(self.bin)!r}\nBINARYEN_ROOT = {str(self.bin)!r}\nNODE_JS = {str(self.bin / 'sdk-node')!r}\n"
        )
        self.env = {
            **os.environ,
            "PATH": str(self.bin) + os.pathsep + os.environ["PATH"],
            "EM_CONFIG": str(config),
            "CMAKE_GENERATOR": "Unix Makefiles",
            "PYTHONDONTWRITEBYTECODE": "1",
        }
        self.output = self.root / "external/build"
        self.evidence = self.root / "external/evidence"

    def execute(self, mode="ok"):
        self.mode.write_text(mode)
        result = subprocess.run(
            [
                sys.executable,
                "-B",
                str(validate.ROOT / "tools/validate.py"),
                "--jobs",
                "3",
                "--build-root",
                str(self.output),
                "--evidence-dir",
                str(self.evidence),
                "wasm",
            ],
            env=self.env,
            capture_output=True,
            text=True,
        )
        calls = [json.loads(line) for line in self.log.read_text().splitlines()]
        report = json.loads((self.evidence / "report.json").read_text())
        return result, calls, report

    def test_cli_full_suite_runtime_and_evidence(self):
        result, calls, report = self.execute()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        configure = next(c for c in calls if c[0] == "emcmake")
        self.assertEqual(
            configure,
            [
                "emcmake",
                str(self.bin / "cmake"),
                "-S",
                str(validate.ROOT),
                "-B",
                str(self.output / "wasm"),
                "-DLITRYN_PROFILE=native",
            ],
        )
        self.assertIn(["cmake", "--build", str(self.output / "wasm"), "-j", "3"], calls)
        ctests = [c for c in calls if c[0] == "ctest" and "--test-dir" in c]
        self.assertEqual(len(ctests), 2)
        self.assertEqual(ctests[0][:-1], ctests[1])
        self.assertEqual(
            ctests[1],
            [
                "ctest",
                "--test-dir",
                str(self.output / "wasm"),
                "-j",
                "3",
                "--output-on-failure",
                "--no-tests=error",
                "--verbose",
            ],
        )
        for n in ("alpha", "beta"):
            self.assertIn(["sdk-node", str(self.output / "wasm" / f"{n}.js")], calls)
        self.assertEqual(report["status"], "passed")
        self.assertEqual(report["selections"][0]["count"], 2)
        meta = json.loads((self.evidence / "wasm-toolchain.json").read_text())
        self.assertEqual(meta["runtimeVersion"], "v24.19.0")
        self.assertEqual(meta["emulator"], [str(self.bin / "sdk-node")])
        self.assertEqual(meta["buildType"], "Debug")
        inventory = json.loads((self.evidence / "wasm-inventory.json").read_text())
        self.assertEqual([v["name"] for v in inventory["tests"]], ["alpha", "beta"])
        self.assertTrue((self.evidence / "wasm-test-artifacts.json").exists())
        self.assertTrue(all((self.evidence / c["log"]).is_file() for c in report["commands"]))

    def test_stage_failures_stop_and_preserve_first_failure(self):
        # Each attempt gets a new directory; no retries overwrite failed evidence.
        for mode, stage, code in [
            ("configure-failure", "configure", 31),
            ("build-failure", "build", 32),
            ("ctest-failure", "test", 33),
        ]:
            with self.subTest(mode=mode):
                self.output = self.root / mode / "build"
                self.evidence = self.root / mode / "evidence"
                self.log.write_text("")
                result, calls, report = self.execute(mode)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(report["status"], "failed")
                self.assertEqual(report["commands"][-1]["exit"], code)
                if stage == "configure":
                    self.assertFalse(any("--build" in c for c in calls))
                if stage != "test":
                    self.assertFalse(any("--test-dir" in c for c in calls))
                if stage == "test":
                    self.assertIn(
                        "first test failure",
                        (self.evidence / report["commands"][-1]["log"]).read_text(),
                    )

    def test_rejects_empty_native_missing_and_disabled_execution(self):
        for mode in (
            "native",
            "empty",
            "wrong-runtime",
            "native-output",
            "missing-output",
            "disabled",
            "bad-runtime",
            "missing-runtime",
        ):
            with self.subTest(mode=mode):
                self.output = self.root / mode / "build"
                self.evidence = self.root / mode / "evidence"
                self.log.write_text("")
                result, calls, report = self.execute(mode)
                self.assertNotEqual(result.returncode, 0, mode)
                self.assertEqual(report["status"], "failed")
                self.assertFalse(
                    any(
                        c[0] == "ctest" and "--test-dir" in c and "--show-only=json-v1" not in c
                        for c in calls
                    ),
                    mode,
                )

    def test_missing_sdk_fails_before_configure(self):
        (self.bin / "emscripten-version.txt").unlink()
        result, calls, report = self.execute()
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(any(c[0] == "emcmake" for c in calls))
        self.assertEqual(report["status"], "failed")

    def test_existing_cache_is_preserved_and_not_reconfigured(self):
        directory = self.output / "wasm"
        directory.mkdir(parents=True)
        cache = directory / "CMakeCache.txt"
        cache.write_text("keep existing configuration")
        result, calls, report = self.execute()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(cache.read_text(), "keep existing configuration")
        self.assertFalse(any(c[0] == "emcmake" for c in calls))
        self.assertEqual(report["status"], "failed")

    def test_workflow_uses_same_gate_and_retains_failures(self):
        workflow = (validate.ROOT / ".github/workflows/native-ci.yml").read_text()
        job = workflow.split("\n  portable-wasm:\n")[1].split("\n  editor-full:\n")[0]
        self.assertIn("runs-on: ubuntu-26.04", job)
        self.assertIn("python3 -B tools/validate.py --jobs 2", job)
        self.assertIn('--evidence-dir "$RUNNER_TEMP/litryn-portable-wasm/evidence" wasm', job)
        self.assertIn("33aee63cfc6362558d3adcc68a333035e75a391f", job)
        self.assertIn("install 6.0.9", job)
        self.assertIn("activate 6.0.9", job)
        self.assertEqual(job.count("set -euo pipefail"), 3)
        self.assertIn("if: always()\n        uses: actions/upload-artifact@v4", job)
        for name in (
            "-setup",
            "/evidence",
            "CMakeCache.txt",
            "CMakeSystem.cmake",
            "CMakeCCompiler.cmake",
            "compile_commands.json",
            "CTestTestfile.cmake",
            "/Testing",
            "wasm-*.json",
        ):
            self.assertIn(name, job)
        self.assertIn("if-no-files-found: error", job)
        for forbidden in (
            "continue-on-error",
            "|| true",
            "npm ",
            "ibus",
            "--suite",
            "inspection",
            "-DCMAKE_BUILD_TYPE",
        ):
            self.assertNotIn(forbidden, job)


class HeaderCheckTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.root = self.directory / "checkout"
        self.default = self.root / "build-validation"
        self.external = self.directory / "external"
        self.public = ["include/litryn/a.h", "include/litryn/z.h"]
        self.private = self.public + ["src/a.h", "src/z.h", "cli/a.h", "cli/z.h"]
        for name in reversed(self.private):
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("/* fixture */\n")
        self.sentinel = self.default / "header-check/header.c"
        self.sentinel.parent.mkdir(parents=True)
        self.sentinel.write_text("existing checkout input\n")
        self.external.mkdir()
        self.output = self.external / "existing-output"
        self.output.write_text("keep build output\n")
        self.evidence = self.external / "evidence/001.log"
        self.evidence.parent.mkdir()
        self.evidence.write_text("keep evidence\n")
        for name, value in (("ROOT", self.root), ("DEFAULT_BUILD_ROOT", self.default)):
            patcher = patch.object(validate, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def arguments(self, *arguments):
        with patch.object(sys, "argv", ["validate.py", *map(str, arguments)]):
            return validate.parse_args()

    def preserved(self):
        self.assertEqual(self.sentinel.read_text(), "existing checkout input\n")
        self.assertEqual(self.output.read_text(), "keep build output\n")
        self.assertEqual(self.evidence.read_text(), "keep evidence\n")
        self.assertEqual(set(self.external.iterdir()), {self.output, self.evidence.parent})
        self.assertEqual(set(self.default.iterdir()), {self.sentinel.parent})
        self.assertEqual(set(self.sentinel.parent.iterdir()), {self.sentinel})

    def expected(self, name):
        return f'#include "{name}"\nint main(void) {{ return 0; }}\n'

    def check_calls(self, calls, compiler, names, build_root):
        self.assertEqual(len(calls), len(names))
        sources = set()
        for (args, contents), name in zip(calls, names):
            source = Path(args[-1])
            self.assertEqual(
                args,
                [
                    "/compiler/" + compiler,
                    "-std=c17",
                    "-Wall",
                    "-Wextra",
                    "-Wpedantic",
                    "-Werror",
                    "-I",
                    str(self.root),
                    "-I",
                    str(self.root / "include"),
                    "-I",
                    str(self.root / "src"),
                    "-I",
                    str(self.root / "cli"),
                    "-fsyntax-only",
                    str(source),
                ],
            )
            self.assertEqual(contents, self.expected(name))
            self.assertTrue(source.is_relative_to(build_root))
            self.assertFalse(source.parent.exists(), "Invocation must remove its scratch directory")
            sources.add(source)
        self.assertEqual(len(sources), 1, "Serial headers may reuse one invocation-owned input")

    def test_standalone_root_inventory_and_cleanup(self):
        for compiler in ("gcc", "clang"):
            for private in (False, True):
                for external in (False, True):
                    with self.subTest(compiler=compiler, private=private, external=external):
                        flags = ["--build-root", str(self.external)] if external else []
                        args = self.arguments(
                            *flags,
                            "headers",
                            "--compiler",
                            compiler,
                            *(["--private"] if private else []),
                        )
                        calls = []

                        def compile_header(command):
                            calls.append((command, Path(command[-1]).read_text()))

                        with (
                            patch.object(validate, "require", return_value="/compiler/" + compiler),
                            patch.object(validate, "run", side_effect=compile_header),
                        ):
                            validate.execute(args)
                        self.check_calls(
                            calls,
                            compiler,
                            self.private if private else self.public,
                            self.external if external else self.default,
                        )
                        self.preserved()

    def test_native_lanes_forward_root_and_compile_every_public_header(self):
        for lane in (None, "gcc-debug", "gcc-release", "clang-release"):
            with self.subTest(lane=lane):
                calls = []
                args = self.arguments(
                    "--build-root", self.external, "native", *(["--lane", lane] if lane else [])
                )
                with (
                    patch.object(validate, "module_check"),
                    patch.object(validate, "configure"),
                    patch.object(validate, "build"),
                    patch.object(validate, "test"),
                    patch.object(validate, "require", side_effect=lambda cc: "/compiler/" + cc),
                    patch.object(
                        validate,
                        "run",
                        side_effect=lambda command: calls.append(
                            (command, Path(command[-1]).read_text())
                        ),
                    ),
                ):
                    validate.execute(args)
                compilers = ["gcc", "gcc", "clang"] if lane is None else [lane.split("-")[0]]
                self.assertEqual(len(calls), len(compilers) * len(self.public))
                for index, compiler in enumerate(compilers):
                    start = index * len(self.public)
                    self.check_calls(
                        calls[start : start + len(self.public)],
                        compiler,
                        self.public,
                        self.external,
                    )
                self.preserved()

    def test_failure_cleans_only_owned_scratch_and_stops_at_first_error(self):
        calls = []
        failure = subprocess.CalledProcessError(23, ["controlled compiler"])

        def compile_header(command):
            calls.append((command, Path(command[-1]).read_text()))
            if len(calls) == 2:
                raise failure

        args = self.arguments("--build-root", self.external, "headers", "--private")
        with (
            patch.object(validate, "require", return_value="/compiler/gcc"),
            patch.object(validate, "run", side_effect=compile_header),
        ):
            with self.assertRaises(subprocess.CalledProcessError) as caught:
                validate.execute(args)
        self.assertIs(caught.exception, failure)
        self.check_calls(calls, "gcc", self.public, self.external)
        self.preserved()

    def test_missing_compiler_and_empty_inventory_preserve_outputs(self):
        args = self.arguments("--build-root", self.external, "headers", "--compiler", "absent-cc")
        with (
            patch.object(validate.shutil, "which", return_value=None),
            patch.object(validate, "run") as execute,
        ):
            with self.assertRaisesRegex(SystemExit, "required program not found: absent-cc"):
                validate.execute(args)
            execute.assert_not_called()
        for name in self.private:
            (self.root / name).unlink()
        with (
            patch.object(validate, "require", return_value="/compiler/gcc"),
            patch.object(validate, "run") as execute,
        ):
            with self.assertRaisesRegex(SystemExit, "no headers found"):
                validate.execute(args)
            execute.assert_not_called()
        self.preserved()

    def test_overlapping_same_compiler_keeps_distinct_stable_inputs(self):
        first_entered, second_advanced, release_second = (threading.Event() for _ in range(3))
        sources, errors = {}, []
        args = self.arguments("--build-root", self.external, "headers", "--compiler", "gcc")

        def compile_header(command):
            name = threading.current_thread().name
            source = Path(command[-1])
            if name == "first" and name not in sources:
                sources[name] = source
                first_entered.set()
                try:
                    self.assertTrue(
                        second_advanced.wait(5), "Second invocation did not reach its next header"
                    )
                    self.assertEqual(
                        source.read_text(),
                        self.expected(self.public[0]),
                        "Other invocation overwrote the live compiler input",
                    )
                    self.assertNotEqual(
                        source, sources["second"], "Concurrent invocations share input"
                    )
                finally:
                    release_second.set()
            elif name == "second":
                if name not in sources:
                    sources[name] = source
                else:
                    second_advanced.set()
                    self.assertTrue(
                        release_second.wait(5), "First invocation did not inspect its input"
                    )
                    self.assertEqual(source.read_text(), self.expected(self.public[1]))

        def invoke():
            try:
                validate.execute(args)
            except BaseException as error:
                errors.append(error)

        first = threading.Thread(target=invoke, name="first")
        second = threading.Thread(target=invoke, name="second")
        with (
            patch.object(validate, "require", return_value="/compiler/gcc"),
            patch.object(validate, "run", side_effect=compile_header),
        ):
            first.start()
            try:
                self.assertTrue(first_entered.wait(5), "First compiler never received its input")
                second.start()
                first.join(10)
            finally:
                release_second.set()
                second_advanced.set()
                first.join(10)
                if second.ident is not None:
                    second.join(10)
            self.assertFalse(first.is_alive() or second.is_alive(), "Test workers must terminate")
        self.assertEqual(errors, [], repr(errors))
        for source in sources.values():
            self.assertTrue(source.is_relative_to(self.external))
            self.assertFalse(source.parent.exists())
        self.preserved()


class BuildProfileTests(unittest.TestCase):
    def test_clang_warnings_are_strict_and_target_local(self):
        # Inspect generated commands, not the spelling of the CMake implementation.
        strict = {
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
            "-Wconversion",
            "-Wsign-conversion",
            "-Wshadow",
            "-Wstrict-prototypes",
            "-Wmissing-prototypes",
            "-Wcast-align",
            "-Wwrite-strings",
            "-Wformat=2",
            "-Wundef",
            "-Wvla",
            "-std=c17",
        }
        with tempfile.TemporaryDirectory() as tmp:
            for profile in ("core", "release", "sanitizer"):
                with self.subTest(profile=profile):
                    directory = Path(tmp) / profile
                    result = subprocess.run(
                        [
                            "cmake",
                            "-S",
                            str(validate.ROOT),
                            "-B",
                            str(directory),
                            "-G",
                            "Unix Makefiles",
                            "-DCMAKE_C_COMPILER=clang",
                            f"-DLITRYN_PROFILE={profile}",
                            "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
                        ],
                        capture_output=True,
                        text=True,
                    )
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    commands = json.loads((directory / "compile_commands.json").read_text())
                    self.assertTrue(commands, "Compile inventory must not be empty")
                    sources = set()
                    upstream = set()
                    for entry in commands:
                        source = Path(entry["file"]).relative_to(validate.ROOT).as_posix()
                        flags = shlex.split(entry["command"])
                        sources.add(source)
                        if source.startswith("dependencies/"):
                            upstream.add(source)
                            self.assertTrue(
                                strict.difference({"-std=c17"}).isdisjoint(flags),
                                f"Project warning policy leaked to {source}",
                            )
                        else:
                            self.assertTrue(strict <= set(flags), (source, flags))
                            self.assertFalse(
                                any(f == "-w" or f.startswith("-Wno-") for f in flags),
                                f"Warning suppression on {source}: {flags}",
                            )
                        self.assertEqual(
                            "-fsanitize=address,undefined" in flags,
                            profile == "sanitizer",
                            (source, flags),
                        )
                    self.assertIn("src/authored_lower.c", sources)
                    self.assertEqual("tests/test_lowering.c" in sources, profile != "core")
                    self.assertEqual(bool(upstream), profile != "core")
                    self.assertFalse(
                        list((directory / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake"))
                    )
                    if profile == "sanitizer":
                        # Static archives propagate instrumentation to their consumers' link step.
                        links = list((directory / "CMakeFiles").glob("*.dir/link.txt"))
                        executables = [p.read_text() for p in links if "-o " in p.read_text()]
                        self.assertTrue(executables, "Missing executable link inventory")
                        for command in executables:
                            self.assertIn("-fsanitize=address,undefined", shlex.split(command))

    def test_profiles_preserve_explicit_disables_and_refuse_cache_switches(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)

            def configure(directory, *args):
                return subprocess.run(
                    ["cmake", "-S", str(validate.ROOT), "-B", str(root / directory), *args],
                    capture_output=True,
                    text=True,
                )

            core = configure(
                "core",
                "-DLITRYN_PROFILE=core",
                "-DCMAKE_CXX_COMPILER=unavailable-cxx",
                "-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE",
            )
            self.assertEqual(core.returncode, 0, core.stdout + core.stderr)
            cache = (root / "core/CMakeCache.txt").read_text()
            self.assertIn("LITRYN_BUILD_EDITING:BOOL=OFF", cache)
            self.assertFalse(list((root / "core/CMakeFiles").glob("*/CMakeCXXCompiler.cmake")))
            switched = configure("core", "-DLITRYN_PROFILE=editor")
            self.assertNotEqual(switched.returncode, 0)
            self.assertIn("requires a new build directory", switched.stderr)
            disabled = configure(
                "disabled", "-DLITRYN_PROFILE=native", "-DLITRYN_BUILD_EDITING=OFF"
            )
            self.assertNotEqual(disabled.returncode, 0)
            self.assertIn("requires LITRYN_BUILD_EDITING=ON", disabled.stderr)
            override = configure(
                "override", "-DLITRYN_PROFILE=native", "-DLITRYN_BUILD_HYPHENATION_LIANG=OFF"
            )
            self.assertEqual(override.returncode, 0, override.stdout + override.stderr)
            self.assertIn(
                "LITRYN_BUILD_HYPHENATION_LIANG:BOOL=OFF",
                (root / "override/CMakeCache.txt").read_text(),
            )
            unknown = configure("unknown", "-DLITRYN_PROFILE=typo")
            self.assertNotEqual(unknown.returncode, 0)
            self.assertIn("Unknown LITRYN_PROFILE", unknown.stderr)


class PrerequisiteTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name) / "checkout"
        self.root.mkdir()
        self.put("CMakeLists.txt", "cmake_minimum_required(VERSION 3.16)\n")
        self.put("wasm/inspection/CMakeLists.txt", "cmake_minimum_required(VERSION 3.16)\n")
        self.put("cmake/Providers.cmake", 'pkg_check_modules(HB REQUIRED "harfbuzz=14.5.0")')
        self.put("dependencies/harfbuzz/LITRYN_MANIFEST.json", '{"version":"14.5.0"}')
        self.put("dependencies/luajit/LITRYN_MANIFEST.json", '{"version":"2.1.1788856981"}')
        for name in [
            "utf8proc/utf8proc.c",
            "sheenbidi/Source/SheenBidi.c",
            "libunibreak/src/linebreak.c",
            "harfbuzz/src/hb-shape.cc",
            "luajit/src/lj_api.c",
        ]:
            self.put("dependencies/" + name, "")
        for name in ["Regular", "Bold", "Italic", "BoldItalic"]:
            self.put("dependencies/fonts/tinos/Tinos-" + name + ".ttf", "fixture")
        self.put("apps/editor/package.json", '{"devDependencies":{"esbuild":"0.28.2"}}')
        self.put(
            "apps/editor/package-lock.json",
            json.dumps(
                {
                    "packages": {
                        "": {"devDependencies": {"esbuild": "0.28.2"}},
                        "node_modules/esbuild": {"version": "0.28.2", "engines": {"node": ">=18"}},
                    }
                }
            ),
        )
        self.put("apps/editor/node_modules/esbuild/package.json", '{"version":"0.28.2"}')
        self.put("sdk/upstream/emscripten/emscripten-version.txt", '"6.0.9"')
        self.put(
            "sdk/.emscripten",
            "LLVM_ROOT = '$CFGDIR/upstream/bin'\nBINARYEN_ROOT = '$CFGDIR/upstream'\nNODE_JS = '$CFGDIR/node'\n",
        )
        for name in ["sdk/node", "sdk/upstream/bin/clang", "sdk/upstream/bin/wasm-opt"]:
            self.put(name, "").chmod(0o755)
        self.put("npm/package.json", '{"version":"11.16.0"}')
        self.calls = []
        self.available = {
            "cmake",
            "ctest",
            "gcc",
            "clang",
            "make",
            "c++",
            "node",
            "npm",
            "emcc",
            "emcmake",
            "pkg-config",
            "google-chrome",
            "firefox",
            "Xwayland",
            "python3",
        }

    def put(self, name, contents):
        p = self.root / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(contents)
        return p

    def which(self, name):
        if name not in self.available:
            return None
        if name in ("emcc", "emcmake"):
            return str(self.root / "sdk/upstream/emscripten" / name)
        if name == "npm":
            return str(self.root / "npm/bin/npm-cli.js")
        return "/tools with spaces/" + name

    def probe(self, argv):
        self.calls.append(argv)
        name = Path(argv[0]).name
        allowed = [
            ("--version",),
            ("-version",),
            ("--exists", "harfbuzz"),
            ("--modversion", "harfbuzz"),
            ("--input-type=module", "-e", prerequisites.NODE_CAPABILITIES),
            ("-B", "-c", prerequisites.DISPLAY_LIBRARIES),
        ]
        self.assertIn(tuple(argv[1:]), allowed)
        output = {
            "cmake": "cmake version 4.3.0",
            "ctest": "ctest version 4.3.0",
            "make": "GNU Make 4.4",
            "node": "v24.18.0",
            "pkg-config": "1.8.1",
        }.get(name, "version 22.1.8")
        if "--modversion" in argv:
            output = "14.5.0"
        if "--input-type=module" in argv:
            output = '{"typescript":true,"websocket":true}'
        return {"status": "available", "reason": "fixture metadata", "output": output}

    def arguments(self, *args):
        with patch.object(sys, "argv", ["validate.py", *args]):
            return validate.parse_args()

    def report(self, *args, probe=None):
        return prerequisites.collect(
            self.root,
            self.arguments("prerequisites", *args),
            which=self.which,
            run_probe=probe or self.probe,
            environ={},
            system="Linux",
            machine="x86_64",
        )

    def test_core_has_only_its_tools_and_no_side_effects(self):
        self.available = {"cmake", "gcc", "make"}
        before = sorted(str(p.relative_to(self.root)) for p in self.root.rglob("*"))
        r = self.report("core")
        self.assertEqual(r["exitCode"], 0)
        self.assertEqual({x["name"] for x in r["requirements"]}, {"python", "cmake", "gcc", "make"})
        self.assertEqual(
            sorted(str(p.relative_to(self.root)) for p in self.root.rglob("*")), before
        )
        self.assertEqual([Path(a[0]).name for a in self.calls], ["cmake", "make", "gcc"])

    def test_missing_and_version_fail_closed(self):
        self.available = {"cmake"}

        def old(argv):
            return {"status": "available", "reason": "fixture", "output": "cmake version 3.15.0"}

        r = self.report("core", probe=old)
        self.assertEqual(r["exitCode"], 1)
        self.assertEqual(
            {x["name"]: x["status"] for x in r["requirements"] if x["name"] != "python"},
            {"cmake": "mismatch", "gcc": "missing", "make": "missing"},
        )
        for result in [
            {"status": "unverified", "reason": "probe timed out", "output": ""},
            {"status": "unverified", "reason": "exited 7", "output": ""},
            {"status": "available", "reason": "fixture", "output": "not a version"},
        ]:
            r = self.report("core", probe=lambda args: result)
            self.assertEqual(r["exitCode"], 1)
            self.assertEqual(r["requirements"][1]["status"], "unverified")

    def test_cmake_patch_minimum_tracks_selected_projects(self):
        self.put("CMakeLists.txt", "cmake_minimum_required(VERSION 3.31.6)\n")
        self.put("wasm/inspection/CMakeLists.txt", "cmake_minimum_required(VERSION 4.4.4)\n")
        for version, core, inspection in [("3.31.5", 1, 1), ("3.31.6", 0, 1), ("4.4.4", 0, 0)]:
            with self.subTest(version=version):

                def probe(argv):
                    if Path(argv[0]).name in ("cmake", "ctest"):
                        return {
                            "status": "available",
                            "reason": "fixture",
                            "output": "cmake version " + version,
                        }
                    return self.probe(argv)

                self.assertEqual(self.report("core", probe=probe)["exitCode"], core)
                self.assertEqual(
                    self.report("inspection-wasm", probe=probe)["exitCode"], inspection
                )

    def test_compiler_wrapper_is_not_executed(self):
        self.available.add("emcc")
        r = self.report("core", "--compiler", "emcc")
        self.assertEqual(r["exitCode"], 1)
        self.assertEqual(
            next(x["status"] for x in r["requirements"] if x["name"] == "emcc"), "unverified"
        )
        self.assertFalse(any(Path(a[0]).name == "emcc" for a in self.calls))

    def test_native_selection_tracks_actual_lanes(self):
        for lane in (None, "gcc-debug", "gcc-release", "clang-release"):
            with (
                self.subTest(lane=lane),
                patch.object(validate, "module_check"),
                patch.object(validate, "build"),
                patch.object(validate, "test"),
                patch.object(validate, "header_check"),
                patch.object(validate, "configure") as configure,
            ):
                validate.native(Path("unused"), 1, lane)
                expected = {call.kwargs["compiler"] for call in configure.call_args_list}
                self.calls.clear()
                r = self.report("native", *(["--lane", lane] if lane else []))
                self.assertEqual(r["exitCode"], 0)
                names = {Path(a[0]).name for a in self.calls}
                self.assertEqual(names & {"gcc", "clang"}, expected)
                self.assertNotIn("node", names)
                self.assertNotIn("c++", names)

    def test_editor_and_wasm_selection(self):
        unit = self.report("editor-app", "--suite", "unit")
        self.assertEqual(unit["exitCode"], 0, unit)
        names = {x["name"] for x in unit["requirements"]}
        self.assertTrue({"gcc", "c++", "node", "npm", "emcc", "emcmake", "GNU make"} <= names)
        self.assertTrue(names.isdisjoint({"firefox", "Xwayland", "google-chrome"}))
        self.assertEqual(
            self.report("editor-app", "--suite", "smoke", "--browser", "google-chrome")["exitCode"],
            0,
        )
        self.available -= {"firefox", "Xwayland"}
        full = self.report("editor-app", "--suite", "full")
        self.assertEqual(full["exitCode"], 1)
        statuses = {x["name"]: x["status"] for x in full["requirements"]}
        self.assertEqual(statuses["firefox"], "missing")
        self.assertEqual(statuses["Xwayland"], "missing")
        self.assertEqual(statuses["Wayland session"], "missing")
        self.assertEqual(statuses["IBus session"], "unverified")
        self.assertNotIn("IBus.init", prerequisites.DISPLAY_LIBRARIES)
        for selector in ["inspection-wasm", "wasm"]:
            self.calls.clear()
            r = self.report(selector)
            self.assertEqual(r["exitCode"], 0, r)
            names = {x["name"] for x in r["requirements"]}
            self.assertEqual("ctest" in names, selector == "wasm")
            self.assertTrue(names.isdisjoint({"gcc", "clang", "c++", "npm", "firefox"}))
            self.assertFalse(any(Path(a[0]).name in ("emcc", "emcmake", "npm") for a in self.calls))

    def test_system_provider_independence(self):
        for value, status in [
            ("14.5.0", "available"),
            ("14.1.0", "mismatch"),
            ("garbled", "unverified"),
        ]:

            def probe(argv):
                result = self.probe(argv)
                if "--modversion" in argv:
                    result["output"] = value
                return result

            r = self.report("harfbuzz", "--provider", "system", probe=probe)
            self.assertEqual(
                next(x["status"] for x in r["requirements"] if x["name"] == "system HarfBuzz"),
                status,
            )
            self.assertEqual(r["exitCode"], 0 if status == "available" else 1)
            self.assertFalse(any(x["name"] == "c++" for x in r["requirements"]))

        def absent(argv):
            return (
                {"status": "unverified", "reason": "exited 1", "output": "", "exit": 1}
                if "--exists" in argv
                else self.probe(argv)
            )

        r = self.report("harfbuzz", "--provider", "system", probe=absent)
        self.assertEqual(
            next(x["status"] for x in r["requirements"] if x["name"] == "system HarfBuzz"),
            "missing",
        )
        self.available.remove("pkg-config")
        self.assertEqual(self.report("harfbuzz", "--provider", "system")["exitCode"], 1)
        self.assertEqual(self.report("harfbuzz")["exitCode"], 0)
        self.assertEqual(self.report("core")["exitCode"], 0)
        self.put("dependencies/harfbuzz/LITRYN_MANIFEST.json", '{"version":"14.1.0"}')
        self.assertEqual(self.report("harfbuzz")["exitCode"], 1)

    def test_packages_and_unknown_sdk_configuration(self):
        p = self.root / "apps/editor/node_modules/esbuild/package.json"
        for content, expected in [
            (None, "missing"),
            ('{"version":"0.1.0"}', "mismatch"),
            ("bad json", "unverified"),
        ]:
            if content is None:
                p.unlink()
            else:
                p.write_text(content)
            r = self.report("editor-app", "--suite", "unit")
            self.assertEqual(r["exitCode"], 1)
            self.assertEqual(
                next(x["status"] for x in r["requirements"] if x["name"] == "node_modules/esbuild"),
                expected,
            )
        sentinel = self.root / "must-not-exist"
        self.put(
            "sdk/.emscripten", f"LLVM_ROOT = __import__('pathlib').Path({str(sentinel)!r}).touch()"
        )
        self.assertEqual(self.report("inspection-wasm")["exitCode"], 1)
        self.assertFalse(sentinel.exists(), "SDK config must never execute")

    def test_dispatch_json_text_and_invalid_options(self):
        report = self.report("core")
        for json_flag in ([], ["--json"]):
            with (
                patch.object(sys, "argv", ["validate.py", "prerequisites", "core", *json_flag]),
                patch.object(prerequisites, "collect", return_value=report),
                patch.object(validate, "Evidence") as evidence,
                patch.object(validate, "execute") as execute,
                contextlib.redirect_stdout(io.StringIO()) as output,
            ):
                self.assertEqual(validate.main(), 0)
                self.assertEqual(
                    output.getvalue().strip(),
                    json.dumps(report, indent=2) if json_flag else prerequisites.render(report),
                )
                evidence.assert_not_called()
                execute.assert_not_called()
        for flags in [
            ["--evidence-dir", "/unused", "prerequisites", "core"],
            ["prerequisites", "core", "--suite", "unit"],
            ["prerequisites", "editor-app", "--provider", "system"],
            ["prerequisites", "editor-app", "--suite", "full", "--browser", "firefox"],
            ["prerequisites", "native", "--compiler", "gcc"],
            ["prerequisites", "typo"],
        ]:
            with (
                self.subTest(flags=flags),
                contextlib.redirect_stderr(io.StringIO()),
                patch.object(sys, "argv", ["validate.py", *flags]),
                patch.object(validate, "Evidence") as evidence,
                patch.object(validate, "execute") as execute,
            ):
                with self.assertRaises(SystemExit) as error:
                    validate.main()
                self.assertEqual(error.exception.code, 2)
                evidence.assert_not_called()
                execute.assert_not_called()

    def test_real_entrypoint_preserves_clean_checkout_and_output_roots(self):
        # No -B / PYTHONDONTWRITEBYTECODE crutch: imports must also stay read-only.
        for name in ("validate.py", "prerequisites.py", "validation_evidence.py"):
            self.put("tools/" + name, (validate.ROOT / "tools" / name).read_text())
        bins = self.root / "tool paths with spaces"
        for name, output in [
            ("gcc", "gcc 16.2.1"),
            ("cmake", "cmake version 4.3.0"),
            ("make", "GNU Make 4.4"),
        ]:
            self.put(
                str(bins.relative_to(self.root) / name),
                f'#!{sys.executable}\nimport sys\nassert sys.argv[1:] == ["--version"]\nprint({output!r})\n',
            ).chmod(0o755)
        self.put("existing-assets/manifest.json", "keep assets")
        self.put("existing-output/sentinel", "keep output")
        env = {
            **os.environ,
            "PATH": str(bins),
            "HOME": str(self.root / "home"),
            "TMPDIR": str(self.root / "tmp"),
        }
        env.pop("PYTHONDONTWRITEBYTECODE", None)
        env.pop("PYTHONPYCACHEPREFIX", None)
        env.pop("CMAKE_GENERATOR", None)
        env.pop("CC", None)

        def contents():
            return {
                str(p.relative_to(self.root)): p.read_bytes() if p.is_file() else None
                for p in self.root.rglob("*")
            }

        before = contents()
        for output in ("new-build", "existing-output"):
            command = [
                sys.executable,
                str(self.root / "tools/validate.py"),
                "--build-root",
                str(self.root / output),
                "prerequisites",
                "core",
                "--json",
            ]
            result = subprocess.run(command, cwd=self.root, env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            self.assertEqual(json.loads(result.stdout)["exitCode"], 0)
            self.assertEqual(
                contents(), before, "Preflight wrote checkout/build/assets/home/temp files"
            )
        # -B covers interpreter startup too, including a caller-configured cache prefix.
        strict = subprocess.run(
            [
                sys.executable,
                "-B",
                str(self.root / "tools/validate.py"),
                "prerequisites",
                "core",
                "--json",
            ],
            cwd=self.root,
            env={**env, "PYTHONPYCACHEPREFIX": str(self.root / "pycache")},
            capture_output=True,
            text=True,
        )
        self.assertEqual(strict.returncode, 0, strict.stderr)
        self.assertEqual(contents(), before)
        command = [
            sys.executable,
            str(self.root / "tools/validate.py"),
            "--evidence-dir",
            str(self.root / "new-evidence"),
            "prerequisites",
            "core",
        ]
        result = subprocess.run(command, cwd=self.root, env=env, capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn("rejects --evidence-dir", result.stderr)
        self.assertEqual(contents(), before)

    def test_metadata_constraints_and_missing_package_entries(self):
        for actual, constraint, expected in [
            ("18.0.0", ">=18", "available"),
            ("16.9.0", ">=18", "mismatch"),
            ("24.18.0", "^20.17.0 || >=22.9.0", "available"),
            ("21.0.0", "^20.17.0 || >=22.9.0", "mismatch"),
            ("24.0.0", "future syntax", "unverified"),
        ]:
            self.assertEqual(prerequisites.engine_status(actual, constraint), expected)
        lock = self.root / "apps/editor/package-lock.json"
        info = json.loads(lock.read_text())
        info["packages"]["node_modules/esbuild"]["bin"] = {"esbuild": "bin/esbuild"}
        lock.write_text(json.dumps(info))
        r = self.report("editor-app", "--suite", "unit")
        self.assertEqual(r["exitCode"], 1)
        missing = {x["name"] for x in r["requirements"] if x["status"] == "missing"}
        self.assertIn("npm link esbuild", missing)
        self.assertIn("node_modules/esbuild executable esbuild", missing)
        # Bad npm metadata must not prevent collecting all missing installed packages.
        self.put("npm/package.json", "bad")
        (self.root / "apps/editor/node_modules/esbuild/package.json").unlink()
        r = self.report("editor-app", "--suite", "unit")
        self.assertEqual(
            next(x["status"] for x in r["requirements"] if x["name"] == "npm metadata"),
            "unverified",
        )
        self.assertEqual(
            next(x["status"] for x in r["requirements"] if x["name"] == "node_modules/esbuild"),
            "missing",
        )

    def test_real_probe_bounds_and_failure_status(self):
        with (
            patch.object(prerequisites, "PROBE_TIMEOUT", 0.15),
            patch.object(prerequisites, "PROBE_LIMIT", 128),
        ):
            for script, reason in [
                ("import time; time.sleep(5)", "timed out"),
                ('print("x" * 1000)', "output limit"),
                ("raise SystemExit(7)", "exited 7"),
            ]:
                result = prerequisites.probe([sys.executable, "-B", "-c", script])
                self.assertEqual(result["status"], "unverified")
                self.assertIn(reason, result["reason"])
                self.assertEqual(result["output"], "")


if __name__ == "__main__":
    unittest.main()
