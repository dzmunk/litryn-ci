#!/usr/bin/env python3
"""Check that code, tests and contracts describe the current product.

Comments in code, test names, and the contracts cite only permanent documents by section. This
check fails on what only the development history used: the retired iteration documents and
their numbered amendments, ROADMAP item numbers, task and slice ids, and gate names. Git history
and the coordinator's briefs keep those. STATUS may carry one "(gate pending)" marker per
capability line until a gate removes it.

It also fails on a contract naming what the tree does not hold: a repo path, a `LITRYN_`/`litryn_`
identifier, a problem code, a command-line flag, a Lua `doc.` function, an option written `name:`
or an editor test hook. ROADMAP's deferred designs name what does not exist yet and are not read;
ABSENT lists the few deliberate mentions of what does not exist.

A section cited by name in a comment or a contract (`LANGUAGE "Names"`, `LANGUAGE §8 "\\ref"`) is a
heading (or one command of a command entry's heading), a bold paragraph label or a table row's
first cell of that document, and a cited chapter number is one of its chapters; a quotation of
four or more words is that document's text.
"""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DIRS = ("src", "app", "cli", "include", "apps", "tests", "tools", "docs", "examples")
SKIP = ("tests/unicode/data/", "tests/fonts/", "apps/editor/node_modules/")
# This check's own test spells what it looks for.
EXEMPT = {"tools/test_current_state.py"}
C_LIKE = {".c", ".h", ".mjs", ".js", ".cjs", ".ts", ".css"}
HASH = {".py", ".cmake", ".sh", ".txt", ".yml", ".yaml", ".toml"}

TASK_ID = (
    r"G[0-9]{1,2}[a-z](?:-[0-9]+[a-z]?)?|G4-[234][a-z]?|W[0-9]{1,2}[a-e]|BR[0-9]+[a-z]?"
    r"|LO[0-9]+[a-z]?|M[0-7][a-z]|R1[0-9][a-z]?|STATUS G[0-9]+[a-z]?"
)
PATTERNS = (
    ("a retired iteration document", re.compile(r"\bLANGUAGE_12\w*|\bLANGUAGE_AND_EDITOR_TASK\b")),
    ("an iteration amendment", re.compile(r"\b[Aa]mendments? [0-9]+\b")),
    ("a ROADMAP item number", re.compile(r"\bROADMAP(?:\]\([^)]*\))? [DF][0-9]+[a-z]?\b")),
    ("a task or slice id", re.compile(rf"(?<![\w#./-])(?:{TASK_ID})(?![\w-])")),
    ("a gate name", re.compile(r"\bgate (?:s[0-9]+|pending)\b")),
)
# STATUS's own marker, which the coordinator removes once a capability is gated.
STATUS_MARKER = re.compile(r"\(gate pending\)")


START = re.compile(r"//|/\*|[\"'`]")
# A string's body up to its closing quote: an escape takes the next character, and only a
# template literal crosses a newline.
BODY = {q: re.compile(rf"(?:[^{q}\\\n]|\\[\s\S])*") for q in "\"'"} | {
    "`": re.compile(r"(?:[^`\\]|\\[\s\S])*")
}


def comments_c(source, strings=False, chars=True):
    """Spans of comments in C-like source (and of string literals when asked; in C a single
    quote is a character, in JavaScript a string)."""
    spans, i, n = [], 0, len(source)
    while (start := START.search(source, i)) is not None:
        i, token = start.start(), start.group(0)
        if token == "//":
            j = source.find("\n", i)
            j = n if j < 0 else j
            spans.append((i, j))
            i = j
        elif token == "/*":
            j = source.find("*/", i + 2)
            j = n if j < 0 else j + 2
            spans.append((i, j))
            i = j
        else:
            j = BODY[token].match(source, i + 1).end()
            if strings and (token != "'" or not chars):
                spans.append((i, j + 1))
            i = j + 1
    return spans


def comments_hash(source):
    spans = []
    for line in re.finditer(r"(?m)^[^\n]*$", source):
        text, quote = line.group(0), None
        for k, ch in enumerate(text):
            if quote:
                if ch == quote:
                    quote = None
            elif ch in "\"'":
                quote = ch
            elif ch == "#":
                spans.append((line.start() + k, line.end()))
                break
    return spans


def markdown(source):
    """Prose: fenced blocks and code spans are blanked, keeping offsets."""
    blank = lambda m: re.sub(r"[^\n]", " ", m.group(0))
    source = re.sub(r"(?ms)^(```|~~~).*?^\1[ \t]*$", blank, source)
    source = re.sub(r"`[^`\n]+`", blank, source)
    return source, [(0, len(source))]


def regions(name, source):
    path = Path(name)
    if path.suffix == ".md":
        return markdown(source)
    if path.suffix in C_LIKE:
        chars = path.suffix in {".c", ".h"}
        return source, comments_c(source, strings=name.startswith("tests/"), chars=chars)
    if path.suffix in HASH or path.name == "CMakeLists.txt":
        return source, comments_hash(source)
    if path.suffix == ".litryn":
        return source, [(m.start(), m.end()) for m in re.finditer(r"(?m)^[ \t]*-- [^\n]*$", source)]
    if path.suffix == ".html":
        return source, [(m.start(), m.end()) for m in re.finditer(r"(?s)<!--.*?-->", source)]
    return source, []


def findings_in(name, source):
    text, spans = regions(name, source)
    if name == "docs/STATUS.md":
        text = STATUS_MARKER.sub(lambda m: " " * len(m.group(0)), text)
    found = []
    for start, end in spans:
        piece = text[start:end]
        for kind, pattern in PATTERNS:
            for match in pattern.finditer(piece):
                line = text.count("\n", 0, start + match.start()) + 1
                found.append(f"{name}:{line}: {kind}: {match.group(0)}")
    return found


def findings(root=ROOT):
    listed = subprocess.run(
        ["git", "ls-files", "-z", "--", *DIRS], cwd=root, check=True, capture_output=True
    ).stdout.decode()
    found = []
    for name in listed.split("\0"):
        if not name or name.startswith(SKIP) or name in EXEMPT:
            continue
        try:
            source = (root / name).read_text()
        except (UnicodeDecodeError, FileNotFoundError, IsADirectoryError):
            continue
        found += findings_in(name, source)
    return found


# Deliberate mentions of what the tree does not hold, each with why it stays.
ABSENT = {
    "apps/editor/node_modules": "installed by npm, never tracked",
    "--profiling-funcs": "the Emscripten flag a size measurement was built with",
    "--init": "podman's flag, which VALIDATION's container note names",
}
CONTRACTS = ("AGENTS.md", "README.md")
CODE = re.compile(
    r"\b(?:problems?|warnings?|codes?|refusals?)\s+([1-4][0-9]{3})\b(?:\s+(?:to|and|or)\s+([1-4][0-9]{3})\b)?"
    r"|\(([1-4][0-9]{3})(?:\s+(?:to|and|or)\s+([1-4][0-9]{3}))?(?=[),;])",
    re.IGNORECASE,
)
HOOK = re.compile(r"[a-z][a-z0-9-]*\.[a-z][a-z0-9-]*")


def tree(root):
    """Tracked files, their directories, and the words of every tracked file but the contracts."""
    listed = subprocess.run(["git", "ls-files", "-z"], cwd=root, check=True, capture_output=True)
    # A tracked file removed from the working tree is not held: the tree is what is checked out.
    files = {
        name
        for name in listed.stdout.decode().split("\0")
        if name and ((root / name).exists() or (root / name).is_symlink())
    }
    dirs = {name.rsplit("/", k)[0] for name in files for k in range(1, name.count("/") + 1)}
    text = []
    for name in sorted(files):
        if (
            name.endswith(".md")
            or name.startswith(("tests/unicode/data/", "tests/fonts/"))
            or name in EXEMPT | {"tools/current_state.py"}
        ):
            continue
        try:
            text.append((root / name).read_text())
        except (UnicodeDecodeError, FileNotFoundError, IsADirectoryError):
            continue
    text = "\n".join(text)
    return files, dirs, set(re.findall(r"[A-Za-z_][A-Za-z0-9_-]*", text)), text


def stale_in(name, source, files, dirs, words, text, problems):
    """What document `name` names in code spans that the tree does not hold."""
    tops = {path.split("/")[0] for path in files if "/" in path}
    prose = re.sub(
        r"(?ms)^(```|~~~).*?^\1[ \t]*$", lambda m: re.sub(r"[^\n]", " ", m.group(0)), source
    )
    found = []

    def report(offset, kind, what):
        if what not in ABSENT:
            line = prose.count("\n", 0, offset) + 1
            found.append(f"{name}:{line}: {kind} the tree does not hold: {what}")

    for span in re.finditer(r"`([^`\n]+)`", prose):
        value, at = span.group(1), span.start()
        first = value.split()[0].rstrip(":,.;)")
        head = first.split("/")[0]
        if "/" in first and head in tops and not re.search(r"[*<>{}\[\]$]", first):
            path = re.sub(r"[#?:].*", "", first).rstrip("/")
            if not (path in files | dirs or any(f"{path}{x}" in files for x in (".c", ".h"))):
                report(at, "a path", path)
        for match in re.finditer(r"\b(?:LITRYN|litryn)_\w*", value):
            ident = match.group(0)
            # A family: `LITRYN_PUBLISHING_*`, `LITRYN_PUBLISHING_HINT_…`, the `litryn_` namespace.
            if ident.endswith("_") or value[match.end() : match.end() + 1] in ("*", "…"):
                if not any(word.startswith(ident) for word in words):
                    report(at, "an identifier", ident + "*")
            elif ident not in words:
                report(at, "an identifier", ident)
        for flag in re.findall(r"(?<![\w-])(--[a-z][a-z0-9-]*[a-z0-9])(?![\w*-])", value):
            if flag not in words and flag not in text:
                report(at, "a flag", flag)
        for function in re.findall(r"\bdoc\.([a-z_]+)", value):
            if function not in words:
                report(at, "a Lua function", "doc." + function)
        option = re.fullmatch(r"([a-z][a-z0-9-]*):(?:\s.*)?", value)
        if option and option.group(1) not in words:
            report(at, "an option", option.group(1) + ":")
        line_start = prose.rfind("\n", 0, at) + 1
        line = prose[line_start : prose.find("\n", at)]
        if "hook" in line and HOOK.fullmatch(value) and value not in text:
            report(at, "a test hook", value)
    blanked = re.sub(r"`[^`\n]+`", lambda m: " " * len(m.group(0)), prose)
    for match in CODE.finditer(blanked):
        for code in match.groups():
            if code and code not in problems:
                report(match.start(), "a problem code", code)
    return found


def stale(root=ROOT):
    files, dirs, words, text = tree(root)
    problems = set(re.findall(r"^([0-9]{4}) ", (root / "protocol/problems.txt").read_text(), re.M))
    found = []
    for name in sorted(files):
        if (name.startswith("docs/") and name.endswith(".md") and name != "docs/ROADMAP.md") or (
            name in CONTRACTS
        ):
            source = (root / name).read_text()
            found += stale_in(name, source, files, dirs, words, text, problems)
    return found


def sections(text):
    """The names a document's sections are cited by, and its chapter numbers."""
    names, chapters = set(), set()
    for heading in re.findall(r"^#{1,6}[ \t]+(.+?)[ \t]*#*$", text, re.MULTILINE):
        number = re.match(r"(\d+)\.\s+", heading)
        if number:
            chapters.add(number.group(1))
            heading = heading[number.end() :]
        # A command entry's heading names each of its commands: `\link, \ref`.
        names |= {plain(heading)} | {plain(part) for part in heading.split(", ")}
    names |= {plain(label) for label in re.findall(r"\*\*([^*\n]+?)\*\*", text)}
    names |= {plain(cell) for cell in re.findall(r"^\|([^|\n]+)\|", text, re.MULTILINE)}
    return names, chapters


def plain(words):
    words = re.sub(r"[*`]", "", words).replace("\\\\", "\\")
    return re.sub(r"\s+", " ", words).strip(" .:").lower()


# A comment's line break and the next line's comment marker read as a space, keeping offsets.
CONTINUATION = re.compile(r"\n[ \t]*(?:\*(?!/)|//|#|--)?[ \t]*")


def index(documents):
    """What citations of `documents` (name to text) may name, and the pattern that finds them."""
    names = "|".join(sorted(documents, key=len, reverse=True))
    cite = re.compile(
        rf"\b({names})(?:\.md)?(?: §(\d+)(?:\.\d+)*)?((?:,? (?:and |or )?\"[A-Za-z`\\\\][^\"]*\")*)"
    )
    cited = {name: sections(text) for name, text in documents.items()}
    return cite, cited, {name: plain(text) for name, text in documents.items()}


def cited_in(name, source, documents):
    """Section names and chapter numbers file `name` cites in comments or prose that are missing."""
    cite, cited, words = documents
    text, spans = regions(name, source)
    found = []
    for start, end in spans:
        piece = CONTINUATION.sub(lambda m: " " * len(m.group(0)), text[start:end])
        for match in cite.finditer(piece):
            document = match.group(1)
            headings, chapters = cited[document]
            line = text.count("\n", 0, start + match.start()) + 1
            if match.group(2) and match.group(2) not in chapters:
                found.append(f"{name}:{line}: a chapter {document} lacks: §{match.group(2)}")
            for quote in re.findall(r'"([^"]*)"', match.group(3)):
                key = plain(quote)
                if key in headings or (len(key.split()) >= 4 and key in words[document]):
                    continue
                quote = " ".join(quote.split())
                found.append(f'{name}:{line}: a section {document} lacks: "{quote}"')
    return found


def citations(root=ROOT):
    documents = index({path.stem: path.read_text() for path in (root / "docs").glob("*.md")})
    listed = subprocess.run(
        ["git", "ls-files", "-z", "--", *DIRS, *CONTRACTS],
        cwd=root,
        check=True,
        capture_output=True,
    ).stdout.decode()
    found = []
    for name in listed.split("\0"):
        if not name or name.startswith(SKIP) or name in EXEMPT:
            continue
        try:
            source = (root / name).read_text()
        except (UnicodeDecodeError, FileNotFoundError, IsADirectoryError):
            continue
        found += cited_in(name, source, documents)
    return found


def main():
    found = findings() + stale() + citations()
    for line in found:
        print(line)
    if found:
        print(f"FAIL: {len(found)} references to development history or to what the tree lacks")
        return 1
    print("PASS: code, tests and contracts cite only current contracts and what the tree holds")
    return 0


if __name__ == "__main__":
    sys.exit(main())
