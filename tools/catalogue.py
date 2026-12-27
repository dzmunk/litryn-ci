#!/usr/bin/env python3
"""Write the catalogue of every text a person reads, and lint it.

The catalogue has two sections, each one text per key, written one per line as a key, one space
and the text:

- problems: protocol/problems.txt, keyed by the wire code a problem, hint or warning travels
  under, with one `colour #RRGGBB` line naming the problem colour (a problem's mark). This writes
  src/problem_text.c (litryn_problem_text, read by litryn compile and the engine),
  src/problem_text.h (with LITRYN_PROBLEM_COLOR), apps/editor/src/problem_text.ts (the
  editor's texts, each capitalized, fetched when first needed) and apps/editor/src/problem_kept.ts
  (the few it says without fetching anything).
- messages: apps/editor/messages/*.txt, keyed by a dotted name: every message the editor shows (a
  refusal, the reason a command is disabled, a confirmation, a progress state's text). This
  writes apps/editor/src/messages/catalogue.ts, which the editor's `say` reads.

It also writes apps/editor/src/edits/math_names.ts, every name maths knows, from src/math_parse.c's
table, from which the editor offers a close name for one maths has not (problem 3150); and the
names in scope from which `litryn compile` and the editor suggest a close one for a name that names
nothing (src/close_name.h): every built-in command, from src/command_names.h, and each built-in
command's options, from src/value_matrix.c's rows (CONTEXT_COMMANDS) and the options their notes
name beside them (`y` the same, with `height`, on an ellipse too: NOTED), into
app/command_options.h and apps/editor/src/edits/scope_names.ts. It fails on a row it cannot place:
a context no command takes, a note naming what NOTED does not list, or a row its reading brace by
brace and an independent reading line by line do not agree on. And apps/editor/src/edits/
parts_names.ts, the commands whose body holds parts, never text (src/command_names.h), where the
edits made on the source read a comment as the parser does.

--check, which tools/validate.py modules runs, fails when a written file differs from what this
writes, or when the lint finds:

- in either section, a malformed or repeated key, two keys holding the same text, or a text using
  an internal term (BANNED);
- among the problems, a code an enum declares without a text, or a text no enum declares, or an
  error that names no stand-in class (LANGUAGE "Problems and their stand-ins") or a warning that
  names one;
- among the messages, a key used nowhere in apps/editor/src, or a place that shows a message to the
  person passing it literal text instead of a key (SINKS), or showing an error's own text instead
  of `shown(error)`;
- in the texts the editor's markup and example list show (VISIBLE: text, labels and titles), an
  internal term.
"""

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROBLEMS = ROOT / "protocol/problems.txt"
PROBLEM_C = ROOT / "src/problem_text.c"
PROBLEM_H = ROOT / "src/problem_text.h"
PROBLEM_TS = ROOT / "apps/editor/src/problem_text.ts"
PROBLEM_KEPT_TS = ROOT / "apps/editor/src/problem_kept.ts"
# The problems the editor says without fetching anything, by the name it reads them as: the
# release gone from its host (4068) leaves nothing more to fetch, problem_text.ts included.
KEPT_PROBLEMS = {"4068": "releaseGone"}
MESSAGES = ROOT / "apps/editor/messages"
MESSAGE_TS = ROOT / "apps/editor/src/messages/catalogue.ts"
SOURCES = ROOT / "apps/editor/src"
MATH_C = ROOT / "src/math_parse.c"
MATH_TS = ROOT / "apps/editor/src/edits/math_names.ts"
MATH_NAME = re.compile(r"\b(?:SYM|LOW|UP|LARGE|NAMED|FORM|ACCENT|SPACE)\(\"([A-Za-z]+)\"")
COMMAND_NAMES = ROOT / "src/command_names.h"
VALUE_MATRIX = ROOT / "src/value_matrix.c"
COLOR_VALUE = ROOT / "src/color_value.c"
OPTIONS_C = ROOT / "app/command_options.h"
SCOPE_TS = ROOT / "apps/editor/src/edits/scope_names.ts"
PARTS_TS = ROOT / "apps/editor/src/edits/parts_names.ts"
STARTERS = ROOT / "examples/starters"
STARTERS_C = ROOT / "cli/starter_catalogue.h"
# Where a value matrix row's context is written, for every context that is no built-in command's
# own name (one that is names that command alone); none for a context written by a declared name
# (a shared value, a declared outline drawn, an artwork's use), whose options are no built-in
# command's. An element takes the text, paragraph and composition properties as its own options
# (LANGUAGE "Resolution"), `\\document` those whose row names it as a supplier; the paragraph box
# only where it draws its own.
TEXT_ELEMENTS = (
    "heading",
    "list",
    "item",
    "caption",
    "quote",
    "title",
    "author",
    "cell",
    "document",
)
CONTEXT_COMMANDS = {
    "value": (),
    "text": ("format", "block", "style", "link", "verb", "verbatim") + TEXT_ELEMENTS,
    "named text": ("format", "block", "style", "link", "verb", "verbatim") + TEXT_ELEMENTS,
    "paragraph": ("block", "style") + TEXT_ELEMENTS,
    "composition": ("block", "style") + TEXT_ELEMENTS,
    "paragraph box": (
        "block",
        "style",
        "heading",
        "list",
        "item",
        "caption",
        "quote",
        "title",
        "author",
    ),
    "object style": ("style",),
    "figure picture": ("group",),
    "outline": (),
    "rectangle value": ("rectangle",),
    "use": (),
}
# The drawn shapes (LANGUAGE §3).
DRAWN = ("rectangle", "ellipse", "line", "path", "union", "intersect", "subtract")
# What a row's note names when it says its option is "on … too" another one's, each phrase the
# built-in commands it names; none for one written by a declared name or the row's own. A phrase
# this does not list fails the generator.
NOTED = {
    "an ellipse": ("ellipse",),
    "a line": ("line",),
    "a path": ("path",),
    "a path's open ends": ("path",),
    "a boolean": ("union", "intersect", "subtract"),
    "a boolean value": ("union", "intersect", "subtract"),
    "a frame": ("frame",),
    "a rectangle written as a value": ("rectangle",),
    "every drawn shape": DRAWN,
    "image": ("image",),
    "group": ("group",),
    "a declared outline": (),
    "a declared outline drawn": (),
    "artwork's use on a page or in an artwork": (),
    "in groups": (),
    "a frame in a page's tree": (),
    "its groups": (),
    "a use in text or a figure's picture": (),
}
# The elements whose own options also set text, paragraph and composition properties (LANGUAGE
# §6): where a value of one is refused, what the option takes is read from those contexts' rows.
TEXT_ELEMENTS = (
    "document",
    "heading",
    "list",
    "item",
    "caption",
    "quote",
    "title",
    "author",
    "cell",
    "link",
    "verb",
)
TEXT_CONTEXTS = ("text", "paragraph", "paragraph box", "composition")

# Words of the implementation, never of a text a person reads: they never need them.
BANNED = (
    "native",
    "capability",
    "capabilities",
    "pending",
    "provenance",
    "revision",
    "revisions",
    "receiver",
    "receivers",
    "acknowledgement",
    "acknowledged",
    "intention",
    "intentions",
    "invocation",
    "planner",
    "worker",
    "admitted",
    "continuation",
    "owner",
    "owners",
    "provider",
)
# Texts outside the catalogue that the person reads: the editor's markup, its text and the
# attributes a person reads or hears, and the example list's names and walkthroughs.
VISIBLE = {
    SOURCES / "index.html": re.compile(
        r">([^<>]+)<|\b(?:title|aria-label|placeholder|alt)=\"([^\"]*)\""
    ),
    SOURCES / "ui" / "dialogs" / "example_catalogue.ts": re.compile(
        r"\b(?:name|tryThis): *\n? *(?:'((?:[^'\\]|\\.)*)'|`([^`]*)`|\"((?:[^\"\\]|\\.)*)\")"
    ),
}
PLACEHOLDER = re.compile(r"\{([a-z][a-z0-9-]*)\}")

# Each problem code band: the enum whose values it holds, offset by its base, and where it is
# declared.
BANDS = (
    (0, 999, 0, "include/litryn/syntax.h", "litryn_syntax_diagnostic_code", "LITRYN_SYNTAX_DIAG_"),
    (1000, 1999, 1000, "app/live_session.h", "litryn_live_phase", "LITRYN_LIVE_"),
    (2000, 2999, 2000, "src/semantic_index.h", "litryn_semantic_issue_kind", "LITRYN_SEMANTIC_"),
    (3000, 3999, 3000, "src/publishing.h", "litryn_publishing_hint", "LITRYN_PUBLISHING_HINT_"),
    (
        4000,
        4999,
        4000,
        "src/publishing.h",
        "litryn_publishing_warning_kind",
        "LITRYN_PUBLISHING_WARNING_",
    ),
)
# Values that are no problem: the empty hint and the ready phase.
# Enum values that travel under no code of their own: a duplicate label is the one id namespace's
# problem, 3271 (litryn_semantic_issue_code), and a label's option in error the code its option's
# (3600, 3601 or 3603).
NO_PROBLEM = {
    "LITRYN_PUBLISHING_HINT_NONE",
    "LITRYN_LIVE_READY",
    "LITRYN_SEMANTIC_DUPLICATE_LABEL",
    "LITRYN_SEMANTIC_LABEL_OPTION",
}
# What an error's stand-in is, by class (LANGUAGE "Problems and their stand-ins"), written in
# brackets before its text; a warning (WARNINGS and above) has none, since it never blocks.
STAND_INS = (
    "closed",
    "text",
    "option",
    "declaration",
    "object",
    "file",
    "layout",
    "reference",
    "export",
    "document",
)
WARNINGS = 4000
STAND_IN = re.compile(r"\[([a-z]+)\] (\S.*)")

MESSAGE_KEY = re.compile(r"[a-z][a-z0-9-]*(\.[a-z0-9][a-z0-9-]*)+")
# A call or field that shows its argument to the person, given literal text.
SINKS = re.compile(
    r"\b(notify|message|refused|refuse|confirm|report|done|say[A-Z]\w*)\(\s*['\"`][A-Z]"
    r"|\breason:\s*['\"`][A-Z]"
    r"|\b(notify|message|refused|report|done)\([^()'\"`]*\?\s*['\"`][A-Z]"
)
# A catalogue text thrown as a plain Error: shown(error) would not show it.
WRAPPED = re.compile(r"\bError\(\s*say\(")
# An error's own text shown as it is: internal text reaches the person.
RAW_ERROR = re.compile(r"String\((error|err|e|reason|problem)\)|\b(error|err)\.message\b")
# Files whose literal texts are not messages: the catalogue's table and its reader.
EXEMPT = {"catalogue.ts", "say.ts"}


def read_lines(
    paths: list[Path], key: re.Pattern[str], skip: str = "#"
) -> tuple[dict[str, str], list[str]]:
    """A section's texts by key, in file order, and what is malformed or repeated; lines
    starting with `skip` are comments or read apart."""
    texts: dict[str, str] = {}
    errors: list[str] = []
    for path in paths:
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if not line or line.startswith(("#", skip)):
                continue
            where = f"{path.relative_to(ROOT)}:{number}"
            name, _, text = line.partition(" ")
            if not key.fullmatch(name) or not text.strip() or text != text.strip():
                errors.append(f"{where}: not a key, one space and a text")
                continue
            if name in texts:
                errors.append(f"{where}: {name} is written twice")
            texts[name] = text
    return texts, errors


def lint_texts(section: str, texts: dict[str, str]) -> list[str]:
    """The lint both sections share: one text per meaning, and no internal term."""
    errors: list[str] = []
    seen: dict[str, str] = {}
    for key, text in texts.items():
        if text in seen:
            errors.append(f"{section} {key} and {seen[text]} hold the same text: keep one")
        seen.setdefault(text, key)
        words = re.findall(r"[A-Za-z]+", PLACEHOLDER.sub("", text).lower())
        for word in sorted(set(words) & set(BANNED)):
            errors.append(f"{section} {key}: '{word}' is an internal term")
    return errors


# The problems section.


def enum_values(path: str, name: str, prefix: str) -> dict[str, int]:
    source = re.sub(r"/\*.*?\*/", "", (ROOT / path).read_text(encoding="utf-8"), flags=re.DOTALL)
    body = re.search(r"typedef enum " + name + r"\s*\{(.*?)\}", source, re.DOTALL)
    if not body:
        raise SystemExit(f"{path}: no enum {name}")
    values: dict[str, int] = {}
    following = 0
    for match in re.finditer(r"\b(" + prefix + r"[A-Z0-9_]+)\s*(?:=\s*(\d+))?", body[1]):
        value = following if match[2] is None else int(match[2])
        values[match[1]] = value
        following = value + 1
    return values


def problem_colour() -> tuple[str, list[str]]:
    """The problem colour, its catalogue's one `colour #RRGGBB` line."""
    lines = [
        line
        for line in PROBLEMS.read_text(encoding="utf-8").splitlines()
        if line.startswith("colour ")
    ]
    found = re.fullmatch(r"colour #([0-9A-F]{6})", lines[0]) if len(lines) == 1 else None
    if not found:
        return "000000", [f"{PROBLEMS.name}: name the problem colour once, as colour #RRGGBB"]
    return found[1], []


def stand_ins(texts: dict[str, str], classes: dict[str, str]) -> list[str]:
    """Take each error's stand-in class off its text into `classes`, and check every error names
    one."""
    errors: list[str] = []
    for code, line in texts.items():
        found = STAND_IN.fullmatch(line)
        if found:
            texts[code] = found[2]
            classes[code] = found[1]
        if int(code) < WARNINGS and (not found or found[1] not in STAND_INS):
            errors.append(f"{PROBLEMS.name}: error {code} names no stand-in class")
        if int(code) >= WARNINGS and found:
            errors.append(f"{PROBLEMS.name}: warning {code} has no stand-in")
    return errors


def remedies(texts: dict[str, str]) -> list[str]:
    """Every problem says what to do: what is wrong, a colon, and its remedy after it."""
    return [
        f"{PROBLEMS.name}: {code} gives no remedy: end it with a colon and what to do"
        for code, text in texts.items()
        if ": " not in text or not text.rsplit(": ", 1)[1].strip()
    ]


def problem_codes(texts: dict[str, str]) -> list[str]:
    errors: list[str] = []
    codes = [int(code) for code in texts]
    if codes != sorted(set(codes)):
        errors.append(f"{PROBLEMS.name}: the codes do not rise")
    declared: set[int] = set()
    for low, high, base, path, name, prefix in BANDS:
        for symbol, value in enum_values(path, name, prefix).items():
            if symbol in NO_PROBLEM:
                continue
            code = base + value
            if not low <= code <= high:
                errors.append(f"{symbol} is code {code}, outside {low} to {high}")
            elif str(code) not in texts:
                errors.append(f"{PROBLEMS.name} has no text for {code} ({symbol})")
            declared.add(code)
    stale = sorted(set(codes) - declared)
    if stale:
        errors.append(f"{PROBLEMS.name} holds codes no enum declares: {stale}")
    return errors


def c_string(text: str) -> str:
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"') + '"'


def capitalized(text: str) -> str:
    return text[0].upper() + text[1:] if text[0].islower() else text


def problem_tables(texts: dict[str, str], classes: dict[str, str], colour: str) -> dict[Path, str]:
    kinds = ",\n".join(f"    LITRYN_PROBLEM_CLASS_{kind.upper()}" for kind in STAND_INS)
    h = f"""/* Generated by tools/catalogue.py from protocol/problems.txt; edit that file. */
#ifndef LITRYN_PROBLEM_TEXT_H
#define LITRYN_PROBLEM_TEXT_H

/* The problem colour, 0xRRGGBB: a problem's mark (LANGUAGE "Problems and their stand-ins"). */
#define LITRYN_PROBLEM_COLOR 0x{colour}u

/* A problem's text by its wire code, from the one catalogue (protocol/problems.txt): what
 * litryn compile prints and the editor shows. NULL for a code the catalogue does not hold. */
const char *litryn_problem_text(unsigned code);

/* What stands in an error's place (LANGUAGE "Problems and their stand-ins"), its class in the
 * catalogue; NONE for a warning or a code the catalogue does not hold. */
typedef enum litryn_problem_class
{{
    LITRYN_PROBLEM_CLASS_NONE = 0,
{kinds}
}} litryn_problem_class;

litryn_problem_class litryn_problem_class_of(unsigned code);

#endif
"""
    rows = "\n".join(
        f"    {{{code}u, {c_string(text)}, "
        + (
            f"LITRYN_PROBLEM_CLASS_{classes[code].upper()}"
            if code in classes
            else "LITRYN_PROBLEM_CLASS_NONE"
        )
        + "},"
        for code, text in texts.items()
    )
    c = f"""/* Generated by tools/catalogue.py from protocol/problems.txt; edit that file. */
#include "problem_text.h"

#include <stddef.h>

static const struct
{{
    unsigned code;
    const char *text;
    litryn_problem_class kind;
}} problems[] = {{
{rows}
}};

/* The row holding `code`, or the table's length. */
static size_t row(unsigned code)
{{
    size_t low = 0;
    size_t high = sizeof(problems) / sizeof(problems[0]);
    while (low < high)
    {{
        const size_t middle = low + (high - low) / 2;
        if (problems[middle].code < code)
        {{
            low = middle + 1;
        }}
        else
        {{
            high = middle;
        }}
    }}
    return low < sizeof(problems) / sizeof(problems[0]) && problems[low].code == code
               ? low
               : sizeof(problems) / sizeof(problems[0]);
}}

const char *litryn_problem_text(unsigned code)
{{
    const size_t at = row(code);
    return at < sizeof(problems) / sizeof(problems[0]) ? problems[at].text : NULL;
}}

litryn_problem_class litryn_problem_class_of(unsigned code)
{{
    const size_t at = row(code);
    return at < sizeof(problems) / sizeof(problems[0]) ? problems[at].kind
                                                       : LITRYN_PROBLEM_CLASS_NONE;
}}
"""
    entries = "\n".join(
        f"    {code}: {json.dumps(capitalized(text), ensure_ascii=False)},"
        for code, text in texts.items()
    )
    ts = f"""// Generated by tools/catalogue.py from protocol/problems.txt; edit that file.
// Each problem's text by its wire code, as litryn compile gives it, capitalized.
export const problemTexts: Readonly<Record<number, string>> = Object.freeze({{
{entries}
}});
"""
    kept = "\n".join(
        f"export const {name} = {json.dumps(capitalized(texts[code]), ensure_ascii=False)};"
        for code, name in KEPT_PROBLEMS.items()
    )
    kept_ts = f"""// Generated by tools/catalogue.py from protocol/problems.txt; edit that file.
// The problems' texts the editor says without fetching anything (problem_text.ts holds them all,
// fetched when first needed): the release gone from its host leaves nothing more to fetch.
{kept}
"""
    return {PROBLEM_C: c, PROBLEM_H: h, PROBLEM_TS: ts, PROBLEM_KEPT_TS: kept_ts}


# The messages section.


def message_table(texts: dict[str, str]) -> dict[Path, str]:
    lines = [
        "// Generated by tools/catalogue.py from apps/editor/messages/*.txt; edit those files.",
        "// Every message the editor shows, by its key; `say` (messages/say.ts) fills its {placeholders}.",
        "export const MESSAGES = Object.freeze({",
    ]
    for key in sorted(texts):
        lines.append(f"    {json.dumps(key)}: {json.dumps(texts[key], ensure_ascii=False)},")
    lines.append("} as const);")
    lines.append("")
    lines.append("/** Each message's placeholders, by its key. */")
    lines.append("export interface MessageValues {")
    for key in sorted(texts):
        names = sorted(set(PLACEHOLDER.findall(texts[key])))
        fields = "; ".join(f"{json.dumps(n)}: string | number" for n in names)
        lines.append(f"    {json.dumps(key)}: {{{(' ' + fields + ' ') if fields else ''}}};")
    lines.append("}")
    lines.append("")
    return {MESSAGE_TS: "\n".join(lines)}


def sources() -> list[Path]:
    """The modules that show messages: not the catalogue and its reader, tests or the test
    harness, which reports to the test runner, not to the person."""
    return [
        p
        for p in sorted(SOURCES.rglob("*.ts"))
        if p.name not in EXEMPT
        and ".test." not in p.name
        and ".browser-test." not in p.name
        and p.parent.name != "testing"
    ]


def message_uses(texts: dict[str, str]) -> list[str]:
    errors: list[str] = []
    files = {path: path.read_text(encoding="utf-8") for path in sources()}
    # The reader uses a key too: the fault text it shows for an internal error.
    used = "\n".join(
        [*files.values(), (SOURCES / "messages" / "say.ts").read_text(encoding="utf-8")]
    )
    for key in texts:
        family = re.fullmatch(r"(.*\.)[0-9]+", key)
        if f"'{key}'" in used or f'"{key}"' in used:
            continue
        if family and f"`{family[1]}${{" in used:
            continue
        errors.append(f"messages {key} is used nowhere in apps/editor/src")
    problems = (
        (SINKS, "a message is written here; give it a catalogue key"),
        (RAW_ERROR, "an error's own text is shown; use shown(error)"),
        (WRAPPED, "a refusal is thrown as an Error; use refusal(key)"),
    )
    for path, text in files.items():
        for pattern, problem in problems:
            for found in pattern.finditer(text):
                line = text.count("\n", 0, found.start()) + 1
                errors.append(f"{path.relative_to(ROOT)}:{line}: {problem}")
    return errors


def visible_terms() -> list[str]:
    """Internal terms in the texts the editor shows outside the catalogue."""
    errors: list[str] = []
    banned = re.compile(r"\b(" + "|".join(BANNED) + r")\b", re.IGNORECASE)
    for path, pattern in VISIBLE.items():
        text = re.sub(
            r"<(script|style)\b[\s\S]*?</\1>",
            lambda m: "\n" * m[0].count("\n"),
            path.read_text(encoding="utf-8"),
        )
        for found in pattern.finditer(text):
            shown = next(group for group in found.groups() if group is not None)
            for word in sorted({w.lower() for w in banned.findall(shown)}):
                line = text.count("\n", 0, found.start()) + 1
                errors.append(f"{path.relative_to(ROOT)}:{line}: '{word}' is an internal term")
    return errors


def math_names() -> tuple[dict[Path, str], list[str]]:
    """Every name src/math_parse.c's table holds, written for the editor."""
    text = MATH_C.read_text(encoding="utf-8")
    start = text.find("static const command commands[] = {")
    end = text.find("};", start)
    if start < 0 or end < 0:
        return {}, [f"{MATH_C.relative_to(ROOT)}: no table of maths names"]
    names = MATH_NAME.findall(text[start:end])
    if not names or len(set(names)) != len(names):
        return {}, [f"{MATH_C.relative_to(ROOT)}: no maths names, or one twice"]
    entries = "\n".join(f"    {json.dumps(name)}," for name in names)
    ts = f"""// Generated by tools/catalogue.py from src/math_parse.c's table of names; edit that table.
// Every name maths knows, without its backslash, in the table's order.
export const mathNames: readonly string[] = Object.freeze([
{entries}
]);
"""
    return {MATH_TS: ts}, []


def c_fields(text: str, constants: dict[str, str] | None = None) -> list[str | None]:
    """The fields of one C initializer, `text` its inside: each a string when it is string
    literals alone, or a name among `constants` for one, joined, else None."""
    fields: list[str | None] = []
    depth, at, literal, other = 0, 0, "", False
    while at < len(text):
        c = text[at]
        if text.startswith("/*", at):
            at = text.index("*/", at) + 2
            continue
        if c == '"':
            end = at + 1
            while text[end] != '"':
                end += 2 if text[end] == "\\" else 1
            if depth == 0:
                literal += re.sub(r"\\(.)", r"\1", text[at + 1 : end])
            at = end + 1
            continue
        name = re.compile(r"\w+").match(text, at)
        if name:
            if depth == 0 and constants and name.group() in constants:
                literal += constants[name.group()]
            else:
                other = True
            at = name.end()
            continue
        if c in "({[":
            depth += 1
        elif c in ")}]":
            depth -= 1
        if depth == 0 and c == ",":
            fields.append(None if other else literal)
            literal, other = "", False
        elif depth > 0 or not c.isspace():
            other |= depth > 0 or c not in ")}]"
        at += 1
    if literal or other:
        fields.append(None if other else literal)
    return fields


def matrix_rows(matrix: str) -> list[tuple[str, str, str, str]] | None:
    """Each row of src/value_matrix.c's table, its context, property, what it admits and its
    suppliers: the table's initializer read brace by brace, a row a macro the table defines writes
    expanded, and a constant for a text read as it."""
    initializers = matrix_initializers(matrix)
    if initializers is None:
        return None
    text = r'"(?:[^"\\]|\\.)*"'
    constants = {
        name: c_fields(literals)[0] or ""
        for name, literals in re.findall(
            rf"^static const char \*const (\w+) =\s*({text}(?:\s*{text})*);", matrix, re.MULTILINE
        )
    }
    rows = []
    for inside in initializers:
        fields = c_fields(inside, constants)
        if len(fields) < 4 or not all(isinstance(f, str) for f in fields[:4]):
            return None
        rows.append((fields[0], fields[1], fields[2], fields[3]))
    return rows


def matrix_initializers(matrix: str) -> list[str] | None:
    """The inside of each row's initializer in src/value_matrix.c's table, a macro's expanded."""
    start = matrix.find("static const litryn_value_row rows[] = {")
    if start < 0:
        return None
    macros: dict[str, tuple[list[str], str]] = {}
    at, depth, row = matrix.index("{", start) + 1, 1, 0
    found: list[str] = []
    while depth:
        if matrix.startswith("\n#", at - 1):
            end = re.compile(r"(?<!\\)\n").search(matrix, at)
            define = re.match(
                r"#define (\w+)\((\w+(?:, \w+)*)\) \\\n(.*)", matrix[at : end.start()], re.DOTALL
            )
            if define:
                macros[define.group(1)] = (
                    define.group(2).split(", "),
                    define.group(3).replace("\\\n", ""),
                )
            at = end.end()
            continue
        if matrix.startswith("/*", at):
            at = matrix.index("*/", at) + 2
            continue
        c = matrix[at]
        call = re.compile(r"(\w+)\(([^()]*)\),").match(matrix, at) if depth == 1 else None
        if call and call.group(1) in macros:
            params, body = macros[call.group(1)]
            args = re.findall(r'"(?:[^"\\]|\\.)*"|[^,\s][^,]*', call.group(2))
            if len(args) != len(params):
                return None
            for param, arg in zip(params, args):
                body = re.sub(rf"\b{param}\b", lambda _, arg=arg: arg.strip(), body)
            body = body.strip()
            found.append(body[1:-1])
            at = call.end()
            continue
        if c == '"':
            at += 1
            while matrix[at] != '"':
                at += 2 if matrix[at] == "\\" else 1
        elif c == "{":
            depth += 1
            if depth == 2:
                row = at + 1
        elif c == "}":
            depth -= 1
            if depth == 1:
                found.append(matrix[row:at])
        at += 1
    return found


def matrix_rows_by_line(matrix: str) -> list[tuple[str, str] | str]:
    """Each row's context and property as the table writes them, a row's first line opening it
    with its context and its property the next literal, or a macro's name where a line calls one
    to write a row: a reading independent of matrix_rows."""
    table = matrix[matrix.find("static const litryn_value_row rows[] = {") :]
    table = table[: table.find("\n};\n")]
    return [
        (row[0], row[1]) if row[2] == "" else row[2]
        for row in re.findall(
            r'^    (?:\{"([^"\n]*)",\s*"([^"\n]*)",|([A-Z_]+)\(.*\),$)', table, re.MULTILINE
        )
    ]


def noted_options(prop: str, expected: str) -> tuple[set[str], set[str], list[str]]:
    """What a row's note says of options beside its own: the options of its own command it names
    (`y` the same, with `height`), and the other built-in commands that take its option (on an
    ellipse too, on `\\intersect` too, on every drawn shape)."""
    siblings: set[str] = set()
    commands: set[str] = set()
    errors: list[str] = []
    named = r"((?:`[a-z][a-z-]*`(?:, | and | or )?)+)"
    if re.fullmatch(r"[a-z-]+", prop):
        for found in re.finditer(named + r" the same\b|\bwith " + named, expected):
            siblings.update(re.findall(r"`([a-z-]+)`", found.group(1) or found.group(2)))
    for found in re.finditer(
        r"\bon ((?:(?!; ).)+?) too\b|(?:^|; )on (every drawn shape)(?=;|$)", expected
    ):
        for phrase in re.split(r", | and ", found.group(1) or found.group(2)):
            command = re.fullmatch(r"`\\([a-z-]+)`", phrase)
            if command:
                commands.add(command.group(1))
            elif phrase in NOTED:
                commands.update(NOTED[phrase])
            else:
                errors.append(f"'{phrase}' in the note of {prop}: add it to NOTED")
    return siblings, commands, errors


def command_options() -> tuple[
    list[str], dict[str, set[str]], list[tuple[str, str, str, str]], list[str]
]:
    """Every built-in command, in order, and each one's options the value matrix lists (its rows
    read brace by brace), and errors. Every row is placed: its context is a built-in command or in
    CONTEXT_COMMANDS, and what its note names is a built-in command's; each row read brace by brace
    is a row read line by line, and its option is among its commands'."""
    header = COMMAND_NAMES.read_text(encoding="utf-8")
    start = header.find("#define LITRYN_BUILT_IN_COMMANDS(X)")
    end = header.find("\n\n", start)
    commands = re.findall(r'X\("([a-z-]+)", "[a-z]*"\)', header[start:end])
    subjects = dict(re.findall(r'X\("([a-z-]+)", "([a-z]+)"\)', header[start:end]))
    if start < 0 or not commands or len(set(commands)) != len(commands):
        return [], {}, [], [f"{COMMAND_NAMES.relative_to(ROOT)}: no table of built-in commands"]
    matrix = VALUE_MATRIX.read_text(encoding="utf-8")
    where = VALUE_MATRIX.relative_to(ROOT)
    rows = matrix_rows(matrix)
    if not rows:
        return [], {}, [], [f"{where}: no rows, or a row whose first four fields are not text"]
    errors: list[str] = []
    by_line = matrix_rows_by_line(matrix)
    if len(by_line) != len(rows) or any(
        isinstance(line, tuple) and line != row[:2] for line, row in zip(by_line, rows)
    ):
        errors.append(f"{where}: its rows read line by line are not its rows read brace by brace")
    options: dict[str, set[str]] = {command: set() for command in commands}
    for command, subject in subjects.items():
        options[command].add(subject)
    placed: dict[tuple[str, str], tuple[str, ...]] = {}
    for context, prop, expected, suppliers in rows:
        takers = CONTEXT_COMMANDS.get(context, (context,) if context in options else None)
        if takers is None or any(command not in options for command in takers):
            errors.append(f"{where}: no built-in command takes the {context} row's {prop}")
            continue
        if suppliers.endswith("; never inherited"):
            takers = tuple(command for command in takers if command != "document")
        siblings, noted, note_errors = noted_options(prop, expected)
        errors += [f"{where}: {error}" for error in note_errors]
        root = re.split(r"[.\[]", prop)[0]
        for command in set(takers) | noted:
            if command not in options:
                errors.append(f"{where}: the {context} row's {prop} names no command {command}")
                continue
            options[command].add(root)
            options[command].update(siblings)
        placed[(context, prop)] = tuple(takers)
    for context, prop in (line for line in by_line if isinstance(line, tuple)):
        root = re.split(r"[.\[]", prop)[0]
        takers = placed.get((context, prop))
        if takers is None or any(root not in options[c] for c in takers):
            errors.append(f"{where}: the {context} row's {prop} is no option of its commands")
    return commands, options, rows, errors


def scope_names() -> tuple[dict[Path, str], list[str]]:
    """Every built-in command, each one's options the value matrix lists (command_options), and
    the built-in colours."""
    commands, options, rows, errors = command_options()
    if errors:
        return {}, errors
    colour_text = COLOR_VALUE.read_text(encoding="utf-8")
    block = re.search(r"\} builtins\[\] = \{(.*?)\};", colour_text, re.DOTALL)
    colours = re.findall(r'\{"([a-z]+)",', block.group(1)) if block else []
    if not colours:
        return {}, [f"{COLOR_VALUE.relative_to(ROOT)}: no table of built-in colours"]
    pairs = [(c, o) for c in sorted(options) for o in sorted(options[c])]
    c_rows = "\n".join(f"    {{{json.dumps(c)}, {json.dumps(o)}}}," for c, o in pairs)
    # Where each built-in command's options are read, nearest first: its own context, those
    # CONTEXT_COMMANDS writes in it, then, for an element taking them, the text contexts.
    row_contexts = list(dict.fromkeys(row[0] for row in rows))
    contexts: dict[str, list[str]] = {}
    for command in sorted(options):
        found = [command] if command in row_contexts else []
        found += [x for x, cs in CONTEXT_COMMANDS.items() if command in cs and x in row_contexts]
        if command in TEXT_ELEMENTS:
            found += [x for x in TEXT_CONTEXTS if x not in found]
        if found:
            contexts[command] = found
    context_rows = "\n".join(
        f"    {{{json.dumps(c)}, {json.dumps(x)}}}," for c in contexts for x in contexts[c]
    )
    c = f"""#ifndef LITRYN_COMMAND_OPTIONS_H
#define LITRYN_COMMAND_OPTIONS_H
/* Generated by tools/catalogue.py from src/value_matrix.c's rows, src/command_names.h and
 * src/color_value.c's built-in colours; edit those. Each built-in command's options, by command,
 * from which a close one is suggested for an option it does not take, and the built-in colours,
 * from which one is suggested for a paint naming nothing (src/close_name.h). */
static const char *const litryn_command_options[][2] = {{
{c_rows}
}};

/* clang-format off */
static const char *const litryn_built_in_colours[] = {{
{"".join(f"    {json.dumps(c)},{chr(10)}" for c in colours)}}};
/* clang-format on */

/* The value matrix contexts each built-in command's options are read in, nearest first: what an
 * option whose value is refused takes is its row's Expected in the first that has it. */
static const char *const litryn_command_contexts[][2] = {{
{context_rows}
}};
#endif
"""
    names = "\n".join(f"    {json.dumps(n)}," for n in commands)
    grouped = "\n".join(
        f"    {json.dumps(c)}: [{', '.join(json.dumps(o) for o in sorted(options[c]))}],"
        for c in sorted(options)
        if options[c]
    )
    ts = f"""// Generated by tools/catalogue.py from src/command_names.h, src/value_matrix.c's rows and
// src/color_value.c's built-in colours; edit those. The names in scope that are the language's
// own, from which a close one is suggested (src/close_name.h): every built-in command, each one's
// options, and the built-in colours.
export const builtInCommands: readonly string[] = Object.freeze([
{names}
]);

export const commandOptions: Readonly<Record<string, readonly string[]>> = Object.freeze({{
{grouped}
}});

export const builtInColours: readonly string[] = Object.freeze([{", ".join(json.dumps(c) for c in colours)}]);
"""
    return {OPTIONS_C: c, SCOPE_TS: ts}, []


def parts_names() -> tuple[dict[Path, str], list[str]]:
    """The commands whose body holds parts, never text (LITRYN_COMMANDS_OF_PARTS). A file of its
    own: the edits that read them are loaded before the names a close one is suggested from."""
    header = COMMAND_NAMES.read_text(encoding="utf-8")
    start = header.find("#define LITRYN_COMMANDS_OF_PARTS(NAME)")
    names = re.findall(r'NAME\("([a-z]+)"\)', header[start : header.find("\nbool", start)])
    if start < 0 or not names:
        return {}, [f"{COMMAND_NAMES.relative_to(ROOT)}: no list of the commands of parts"]
    rows = "\n".join(f"    '{name}'," for name in names)
    ts = f"""// Generated by tools/catalogue.py from src/command_names.h; edit that. The commands whose body
// holds parts, never text: there `--` opens a comment wherever it stands on its line.
export const commandsOfParts: readonly string[] = [
{rows}
];
"""
    return {PARTS_TS: ts}, []


def starter_catalogue() -> tuple[dict[Path, str], list[str]]:
    """The starters' names and descriptions, examples/starters/starters.json, for `litryn new`:
    each names one examples/starters/ID.litryn, and every such file is listed."""
    listed = json.loads((STARTERS / "starters.json").read_text(encoding="utf-8"))
    ids = [starter["id"] for starter in listed]
    files = sorted(path.stem for path in STARTERS.glob("*.litryn"))
    if sorted(ids) != files or len(set(ids)) != len(ids):
        return {}, [f"examples/starters/starters.json lists {ids}, the directory holds {files}"]
    rows = "\n".join(
        f"    {{{json.dumps(s['id'])}, {json.dumps(s['description'], ensure_ascii=False)}}},"
        for s in listed
    )
    c = f"""#ifndef LITRYN_STARTER_CATALOGUE_H
#define LITRYN_STARTER_CATALOGUE_H
/* Generated by tools/catalogue.py from examples/starters/starters.json; edit that. The editor's
 * starters, each examples/starters/ID.litryn, with the description its File > New shows, in its
 * order; the first, blank, is its Create document, and the one `litryn new` copies when none is
 * named. */
static const struct
{{
    const char *id, *description;
}} litryn_starters[] = {{
{rows}
}};
#endif
"""
    return {STARTERS_C: c}, []


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="lint and compare; write nothing")
    args = parser.parse_args()
    problems, errors = read_lines([PROBLEMS], re.compile(r"[1-9][0-9]*"), "colour ")
    colour, colour_errors = problem_colour()
    errors += colour_errors
    messages, message_errors = read_lines(sorted(MESSAGES.glob("*.txt")), MESSAGE_KEY)
    errors += message_errors
    classes: dict[str, str] = {}
    errors += stand_ins(problems, classes)
    errors += remedies(problems)
    errors += problem_codes(problems)
    errors += lint_texts("problems", problems)
    errors += lint_texts("messages", messages)
    if args.check:
        errors += message_uses(messages)
        errors += visible_terms()
    maths, math_errors = math_names()
    errors += math_errors
    scopes, scope_errors = scope_names()
    errors += scope_errors
    parts, parts_errors = parts_names()
    errors += parts_errors
    starters, starter_errors = starter_catalogue()
    errors += starter_errors
    written = {
        **problem_tables(problems, classes, colour),
        **message_table(messages),
        **maths,
        **scopes,
        **parts,
        **starters,
    }
    if args.check:
        for path, text in written.items():
            if not path.exists() or path.read_text(encoding="utf-8") != text:
                errors.append(f"{path.relative_to(ROOT)} differs: run tools/catalogue.py")
    for error in errors:
        print(error, file=sys.stderr)
    if errors or args.check:
        return 1 if errors else 0
    for path, text in written.items():
        path.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
