#!/usr/bin/env python3
"""Find code nothing uses.

    dead_code.py [--build DIR] [--write-baseline]

- C: link-visible functions and objects of the project's own link units (src, app, cli,
  benchmarks) that no other link unit references, or only tests do, read with `nm` from the object files of a
  built tree (--build). Only the public ABI, what include/litryn declares, may go unreferenced. A
  function its own file also uses is production code that tests call directly; one only tests use
  stays only as an oracle or a test hook, which the comment before its declaration opens with
  "Oracle:" (a reference or full-recomputation check) or "Test hook:" (a probe or fault injection
  that a required test needs).
- TypeScript: editor sources (apps/editor/src) that nothing imports, and exports no other module
  imports and no test or tool names.
- CSS: classes the editor's stylesheets define that no editor source, page or test names.
- Protocol: response fields, operations, records and limits of protocol/editor_app.json that no
  JavaScript or TypeScript reader names.

Without --build the C part is skipped (the modules lane runs the rest; `validate.py dead` builds a
tree and runs all of it). Findings are compared with tools/dead_code_baseline.txt, which may only
shrink: a finding not in it fails, and so does a baseline line that is no longer found.
"""

import argparse
import functools
import json
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BASELINE = ROOT / "tools/dead_code_baseline.txt"
EDITOR = ROOT / "apps/editor/src"
# What reads the editor's sources, styles and wire besides the editor itself.
READERS = ("apps", "tests", "tools", "benchmarks")
TEXT = {".ts", ".mjs", ".js", ".html", ".py", ".cjs", ".mts"}


def tracked(*dirs):
    out = subprocess.run(
        ["git", "ls-files", "-z", "--", *dirs], cwd=ROOT, check=True, capture_output=True
    ).stdout
    return [ROOT / p for p in out.decode().split("\0") if p and (ROOT / p).is_file()]


def read(path):
    return path.read_text(errors="replace")


# --- C -------------------------------------------------------------------------------------------


COMMENT_OR_LITERAL = re.compile(
    r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S
)


@functools.cache
def function_bodies(source):
    """A source's text with comments and literals blanked (offsets kept), and each top-level brace
    block's span with the function it is the body of (None for an initializer or a type)."""
    code = COMMENT_OR_LITERAL.sub(lambda m: re.sub(r"[^\n]", " ", m[0]), read(ROOT / source))
    bodies, depth, head, owner, start = [], 0, 0, None, 0
    for m in re.finditer(r"[{};]", code):
        if m[0] == "{":
            if depth == 0:
                signature = code[max(head, m.start() - 4000) : m.start()]
                name = re.search(r"\b([A-Za-z_]\w*)\s*\(", signature)
                owner = name[1] if name and "=" not in signature else None
                start = m.start()
            depth += 1
        elif m[0] == "}":
            depth -= 1
            if depth == 0:
                bodies.append((start, m.end(), owner))
                head = m.end()
        elif depth == 0:
            head = m.end()
    return code, bodies


def own_file_uses(source, name):
    """Whether a source names `name` in another function's body or a file-scope initializer: a
    call or an address taken, not its own definition or a declaration."""
    code, bodies = function_bodies(source)
    for m in re.finditer(rf"\b{re.escape(name)}\b", code):
        if any(s <= m.start() < e and o != name for s, e, o in bodies):
            return True
    return False


@functools.cache
def annotations():
    """Names whose src, app or cli header declaration follows a comment opening with "Oracle:" (a
    reference or full-recomputation check) or "Test hook:" (a probe or fault injection a required
    test needs). The comment may introduce several declarations in a row."""
    names = set()
    for header in tracked("src", "app", "cli"):
        if header.suffix != ".h":
            continue
        marked = False
        for block in re.split(r"\n\s*\n", read(header)):
            for part in re.split(r"(/\*.*?\*/)", block, flags=re.S):
                if part.startswith("/*"):
                    marked = bool(re.match(r"/\*\s*(?:Oracle|Test hook):", part))
                elif marked:
                    names |= set(re.findall(r"\b(litryn_\w+)\s*\(", part))
            marked = False
    return names


BROWSER = "__EMSCRIPTEN__"


def browser_branches(source):
    """The lines of a C source only the browser engine compiles: inside `#ifdef __EMSCRIPTEN__` or
    `#if defined(__EMSCRIPTEN__)`, or the `#else` of `#ifndef __EMSCRIPTEN__`, however nested."""
    # Per open conditional: whether its current branch is the browser's alone, and whether its
    # #else would be (an #ifndef __EMSCRIPTEN__).
    kept, stack = [], []
    for line in source.splitlines():
        directive = re.match(r"\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)", line)
        if not directive:
            if any(browser for browser, _ in stack):
                kept.append(line)
            continue
        word, test = directive[1], directive[2]
        named = bool(re.fullmatch(rf"\s*(?:defined\s*\(\s*)?{BROWSER}\s*\)?\s*", test))
        if word in ("ifdef", "if"):
            stack.append((named, False))
        elif word == "ifndef":
            stack.append((False, named))
        elif stack and word == "elif":
            stack[-1] = (False, False)
        elif stack and word == "else":
            stack[-1] = (stack[-1][1], False)
        elif stack and word == "endif":
            stack.pop()
    return "\n".join(kept)


def built_objects(build):
    """The objects a tree's targets are made of, each with its source. A tree built before keeps
    those its targets no longer have, of a source that moved to another: they tell of no code."""
    for made in json.loads(read(build / "compile_commands.json")):
        obj = Path(made["directory"], re.search(r"\s-o\s+(\S+)", made["command"])[1])
        source = Path(made["file"]).resolve()
        if source.is_relative_to(ROOT) and obj.is_file():
            yield obj, source.relative_to(ROOT).as_posix()


def c_findings(build):
    """Symbols each source defines and references, unioned over every object built from it."""
    defined, referenced = defaultdict(set), defaultdict(set)
    for obj, source in built_objects(build):
        if not re.match(r"(src|app|cli|tests|benchmarks)/", source):
            continue
        listing = subprocess.run(
            ["nm", "-P", str(obj)], check=True, capture_output=True, text=True
        ).stdout
        for line in listing.splitlines():
            parts = line.split()
            if len(parts) < 2:
                continue
            if parts[1] == "U":
                referenced[source].add(parts[0])
            elif parts[1] in "TDBRGSCV":
                defined[source].add(parts[0])
    # Sources this tree does not compile (another profile's, the Wasm hosts'), and the browser
    # engine's branches of those it does: a symbol they name counts as used by them, so a profile's
    # or a target's choice never makes another's code look dead.
    compiled = set(defined) | set(referenced)
    unbuilt = defaultdict(set)
    for path in tracked("src", "app", "cli", "benchmarks", "wasm", "tests"):
        source = path.relative_to(ROOT).as_posix()
        if path.suffix != ".c":
            continue
        text = read(path) if source not in compiled else browser_branches(read(path))
        for name in set(re.findall(r"\b[A-Za-z_]\w*\b", text)):
            unbuilt[name].add(source)
    public = set()
    for header in (ROOT / "include/litryn").glob("*.h"):
        public |= set(re.findall(r"\b(litryn_\w+)\s*(?:\(|\[|;)", read(header)))
    users = defaultdict(set)
    for source, names in referenced.items():
        for name in names:
            users[name].add(source)
    findings = []
    for source, names in defined.items():
        if source.startswith("tests/"):
            continue
        for name in names:
            if name == "main" or name in public:
                continue
            others = (users[name] | unbuilt[name]) - {source}
            if any(not user.startswith("tests/") for user in others):
                continue
            if others and (own_file_uses(source, name) or name in annotations()):
                continue
            where = "tests only" if others else "its own file only"
            findings.append(f"c {source} {name}: referenced by {where}")
    return findings


# --- TypeScript ----------------------------------------------------------------------------------

IMPORT = re.compile(
    r"""(?:import|export)\s+(?:type\s+)?(?:([\w$*\s{},]+?)\s+from\s+)?['"](\.[^'"]+)['"]"""
    r"""|import\(\s*['"](\.[^'"]+)['"]\s*\)"""
)
EXPORT = re.compile(
    r"^export\s+(?:declare\s+)?(?:default\s+)?(?:async\s+)?(?:abstract\s+)?"
    r"(?:function\*?|const|let|var|class|interface|type|enum)\s+([A-Za-z_$][\w$]*)",
    re.M,
)


def resolve(module, spec):
    base = (module.parent / spec).resolve()
    for candidate in (base, base.with_name(base.name + ".ts"), base / "index.ts"):
        if candidate.is_file() and candidate.suffix == ".ts":
            return candidate
    return None


def ts_findings():
    modules = sorted(p for p in EDITOR.rglob("*.ts") if not p.name.endswith(".d.ts"))
    imports = defaultdict(list)  # module -> [(clause, target)]
    for module in modules:
        for m in IMPORT.finditer(read(module)):
            target = resolve(module, m[2] or m[3])
            if target:
                # A dynamic import's members are read off its result: "**" stands for any name
                # the importing module writes.
                imports[module].append((m[1] or ("**" if m[3] else ""), target))
    # Modules named by path outside the editor's sources: build entries, tests, tools.
    outside = [p for p in tracked(*READERS) if p.suffix in TEXT and not p.is_relative_to(EDITOR)]
    by_path = {m.relative_to(ROOT).as_posix(): m for m in modules}
    named = {}
    for path in outside:
        text = read(path)
        rels = set(re.findall(r"apps/editor/src/[\w/.-]+", text))
        if "apps/editor/src" in text:
            # Paths relative to the sources (an entry a test writes there), and the test suffixes
            # a runner collects every file by (editor_units.mjs: *.test.ts).
            rels |= {"apps/editor/src/" + r for r in re.findall(r"""['"]\./([\w/.-]+)['"]""", text)}
            for suffix in set(re.findall(r"""['"](\.[\w-]*test\.ts)['"]""", text)):
                rels |= {r for r in by_path if r.endswith(suffix)}
        # A test's loader names a module by its base name: `await load('publishing_canvas')`.
        for base in re.findall(r"""\bload\(\s*['"]([\w/.-]+)['"]""", text):
            rels |= {r for r in by_path if r.endswith("/" + base + ".ts")}
        for rel in rels:
            module = by_path.get(rel) or by_path.get(rel + ".ts")
            if module:
                named.setdefault(module, []).append(text)
        if path.suffix == ".ts":
            for m in IMPORT.finditer(text):
                target = resolve(path, m[2] or m[3])
                if target in modules:
                    named.setdefault(target, []).append(text)
    reached, todo = set(), [m for m in modules if m in named]
    while todo:
        module = todo.pop()
        if module not in reached:
            reached.add(module)
            todo.extend(target for _, target in imports[module])
    findings = [
        f"ts {m.relative_to(ROOT).as_posix()}: no module imports it"
        for m in modules
        if m not in reached
    ]
    # Names each module's exports are imported under, through `export *` chains.
    used = defaultdict(set)
    whole = set()
    for module in modules:
        text = read(module)
        for clause, target in imports[module]:
            clause = clause.strip()
            if clause == "**":
                used[target] |= set(re.findall(r"[\w$]+", text))
                continue
            if clause == "*" or clause.startswith("* as"):
                if clause.startswith("* as"):
                    space = clause.split()[-1]
                    used[target] |= set(re.findall(rf"\b{re.escape(space)}\.(\w+)", text))
                else:
                    whole.add((module, target))
                continue
            for part in re.findall(r"\{([^}]*)\}", clause):
                for item in part.split(","):
                    item = item.strip().removeprefix("type ").strip()
                    if item:
                        used[target].add(item.split(" as ")[0].strip())
            if clause and not clause.startswith("{"):
                used[target].add("default")
    changed = True
    while changed:
        changed = False
        for outer, inner in whole:
            extra = used[outer] - used[inner]
            if extra:
                used[inner] |= extra
                changed = True
    for module in modules:
        if module not in reached:
            continue
        texts = set()
        for text in named.get(module, []):
            texts |= set(re.findall(r"[\w$]+", text))
        for name in EXPORT.findall(read(module)):
            if name in used[module] or name in texts:
                continue
            findings.append(f"ts {module.relative_to(ROOT).as_posix()} {name}: export not imported")
    return findings


# --- CSS -----------------------------------------------------------------------------------------


def css_findings():
    sources = [
        read(p)
        for p in tracked("apps", "tests", "tools")
        if p.suffix in {".ts", ".mjs", ".js", ".html"}
    ]
    text = "\n".join(sources)
    words = set(re.findall(r"[\w-]+", text))
    # Prefixes classes are composed from at run time: `prefix-${…}` or 'prefix-' + …
    composed = set(re.findall(r"([\w-]*[\w][-_])(?:\$\{|['\"`]\s*\+)", text))
    findings = []
    for sheet in sorted(EDITOR.rglob("*.css")):
        body = re.sub(r"/\*.*?\*/", "", read(sheet), flags=re.S)
        body = re.sub(r"url\([^)]*\)", "", body)
        classes = set(re.findall(r"\.(-?[A-Za-z_][\w-]*)", re.sub(r"\{[^{}]*\}", "{}", body)))
        for name in sorted(classes):
            # The vendored code editor's own classes (cm-…), which it sets itself.
            if name in words or name.startswith("cm-"):
                continue
            # A composed name supplies the last part only: `tone-${x}` covers .tone-warning.
            if any(
                name[: i + 1] in composed and re.fullmatch(r"[A-Za-z0-9]+", name[i + 1 :])
                for i, ch in enumerate(name)
                if ch in "-_"
            ):
                continue
            findings.append(f"css {sheet.relative_to(ROOT).as_posix()} .{name}: no source names it")
    return findings


# --- Protocol ------------------------------------------------------------------------------------


def protocol_findings():
    protocol = json.loads(read(ROOT / "protocol/editor_app.json"))
    readers = "\n".join(
        read(p)
        for p in tracked("apps", "tests", "tools")
        if p.suffix in {".ts", ".mjs", ".js"} and p.name != "protocol_constants.mjs"
    )
    native = set()
    for p in tracked("app", "cli", "src"):
        if p.suffix in {".c", ".h"} and p.name != "editor_protocol.h":
            native |= set(re.findall(r"\bLITRYN_APP_\w+", read(p)))
    findings = []
    named = defaultdict(set)
    for group, name in re.findall(r"\b(FIELD|OP|RECORD|LIMIT)\.(\w+)", readers):
        named[group].add(name)
    # A field read by a template, FIELD[`${word}_${part}`], or at a base plus an index from a list
    # of names, FIELD.first + i: the quoted words of the same file name what it reads.
    quoted = set()
    for p in tracked("apps", "tests", "tools"):
        text = read(p) if p.suffix in {".ts", ".mjs", ".js"} else ""
        if "FIELD[`" in text or re.search(r"FIELD\.\w+\s*\+\s*[a-z]\b", text):
            quoted |= set(re.findall(r"['\"](\w+)['\"]", text))
    # A field is read with its numbered run (FIELD.cpu_us_0 to a slice's end, or a base plus an
    # index): any member of the run, by the name before its number, counts.
    runs = {
        re.split(r"_\d+(?:_|$)", name)[0]
        for name in named["FIELD"]
        if re.search(r"_\d+(?:_|$)", name)
    }

    # Fields read as a run: fields.slice(FIELD.first, FIELD.end).
    order = protocol["response"]
    sliced = set()
    for first, end in re.findall(r"slice\(\s*FIELD\.(\w+)\s*,\s*FIELD\.(\w+)\s*\)", readers):
        if first in order and end in order:
            sliced |= set(order[order.index(first) : order.index(end)])
    # Operations a reader sends by number (op = 8).
    numbers = {int(n) for n in re.findall(r"\bop\s*={1,3}\s*(\d+)\b", readers)}

    def field_read(name):
        if name in named["FIELD"] or name in sliced or name in quoted:
            return True
        if name.rsplit("_", 1)[0] in quoted:
            return True
        return bool(re.search(r"_\d+(?:_|$)", name)) and re.split(r"_\d+(?:_|$)", name)[0] in runs

    groups = {
        "FIELD": protocol["response"],
        "OP": list(protocol["operations"]),
        "RECORD": list(protocol["records"]),
        "LIMIT": list(protocol["limits"]),
    }
    for group, names in groups.items():
        for name in names:
            js = field_read(name) if group == "FIELD" else name in named[group]
            c = f"LITRYN_APP_{group}_{name.upper().replace('-', '_').replace('.', '_')}" in native
            if group == "OP":
                js = js or protocol["operations"][name] in numbers
            if group == "FIELD" and not js:
                findings.append(f"protocol field {name}: no reader names it")
            elif group != "FIELD" and not (js or c):
                findings.append(f"protocol {group.lower()} {name}: nothing names it")
    return findings


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--build", type=Path)
    parser.add_argument("--write-baseline", action="store_true")
    args = parser.parse_args()
    findings = ts_findings() + css_findings() + protocol_findings()
    if args.build:
        findings += c_findings(args.build.resolve())
    findings = sorted(set(findings))
    if args.write_baseline:
        BASELINE.write_text("".join(f + "\n" for f in findings))
        print(f"wrote {len(findings)} findings to {BASELINE.relative_to(ROOT)}")
        return 0
    baseline = set(BASELINE.read_text().splitlines()) if BASELINE.exists() else set()
    if not args.build:
        baseline = {line for line in baseline if not line.startswith("c ")}
    new = [f for f in findings if f not in baseline]
    gone = sorted(baseline - set(findings))
    for f in new:
        print(f"DEAD {f}")
    for f in gone:
        print(f"GONE {f} (remove it from {BASELINE.relative_to(ROOT)})")
    if new or gone:
        return 1
    kinds = "C, TypeScript, CSS and protocol" if args.build else "TypeScript, CSS and protocol"
    print(f"PASS: no unused {kinds} beyond the {len(findings)} recorded in the baseline")
    return 0


if __name__ == "__main__":
    sys.exit(main())
