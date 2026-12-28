#!/usr/bin/env python3
"""Checks that keep LANGUAGE's statements and the engine from drifting apart, run offline by
tools/check_docs.py; tests/language_claims.mjs runs each claim's sample through `litryn compile`.

- refusal_code_errors: every row of a refusal table (`| Problem | Code | When |`) names its problem
  by code: codes, or ranges `A to B`, that the catalogue (protocol/problems.txt) holds.
- claim_errors: every "not implemented" claim LANGUAGE makes outside a generated options table is
  followed, in its paragraph or table row, by the sample proving it, `<!-- refused CODE: SOURCE -->`,
  CODE catalogued. The options tables are the value matrix's, whose refused spellings
  tests/test_value_matrix.c proves.
- limit_errors: each bound the Limits table states for a named option is the bound the value
  matrix (src/value_matrix.c) states for it; the matrix's refused samples, which its test proves
  refused, hold the values just outside each whole range it states.
- form_errors: a command's form row (`| Command | Options | Meaning |`) names every option the
  command takes, as the value matrix places them (tools/catalogue.py); tests/language_claims.mjs
  writes each option a row names on its command and fails one the engine does not know.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import catalogue

CODE_CELL = re.compile(r"\d+(?: to \d+)?(?:, \d+(?: to \d+)?)*")
SAMPLE = re.compile(r"<!-- refused (\d+): (.*?) -->", re.DOTALL)


def catalogue_codes(text: str) -> set[int]:
    """The codes protocol/problems.txt holds."""
    return {int(m) for m in re.findall(r"^(\d+) ", text, re.MULTILINE)}


def cells(row: str) -> list[str]:
    """A table row's cells; a pipe escaped, or inside backticks, stays in its cell."""
    result, cell, code = [], "", False
    body = row.strip()
    body = body.removeprefix("|")
    body = body[:-1] if body.endswith("|") and not body.endswith("\\|") else body
    k = 0
    while k < len(body):
        c = body[k]
        if c == "\\" and k + 1 < len(body):
            cell += body[k : k + 2]
            k += 2
            continue
        if c == "`":
            code = not code
        if c == "|" and not code:
            result.append(cell.strip())
            cell = ""
        else:
            cell += c
        k += 1
    result.append(cell.strip())
    return result


def tables(text: str):
    """Each Markdown table outside code fences: (line of its header, header cells, body rows as
    (line, cells))."""
    lines = text.split("\n")
    fenced = False
    i = 0
    while i < len(lines):
        line = lines[i]
        if re.match(r"^(```|~~~)", line):
            fenced = not fenced
        if (
            not fenced
            and line.startswith("|")
            and i + 1 < len(lines)
            and re.match(r"^\|( *:?-+:? *\|)+ *$", lines[i + 1])
        ):
            body = []
            j = i + 2
            while j < len(lines) and lines[j].startswith("|"):
                body.append((j + 1, cells(lines[j])))
                j += 1
            yield i + 1, cells(line), body
            i = j
            continue
        i += 1


def codes_of(cell: str) -> list[int] | None:
    """The codes a Code cell names, each of a range included; None when it names none."""
    if not CODE_CELL.fullmatch(cell):
        return None
    found: list[int] = []
    for part in cell.split(", "):
        low, _, high = part.partition(" to ")
        found += range(int(low), int(high or low) + 1)
    return found


def refusal_code_errors(name: str, text: str, catalogue_set: set[int]) -> list[str]:
    errors = []
    for _, header, body in tables(text):
        if header[:2] != ["Problem", "Code"]:
            continue
        for line, row in body:
            codes = codes_of(row[1] if len(row) > 1 else "")
            if codes is None:
                errors.append(f"{name}:{line}: a refusal row names no problem code: {row[0][:60]}")
                continue
            missing = [c for c in codes if c not in catalogue_set]
            if missing:
                errors.append(
                    f"{name}:{line}: problem {', '.join(map(str, missing))} is not in the"
                    f" catalogue (protocol/problems.txt): {row[0][:60]}"
                )
    return errors


def generated(text: str) -> list[tuple[int, int]]:
    """The spans of the generated options tables."""
    return [
        (m.start(), m.end())
        for m in re.finditer(r"<!-- options: [^>]*-->.*?<!-- options:end -->", text, re.DOTALL)
    ]


def claims(text: str):
    """Each "not implemented" claim outside the generated tables and the document's opening
    paragraph, which says how claims are marked: (line, the paragraph or table row holding it)."""
    spans = generated(text)
    opening = text.index("\n\n", text.index("\n\n") + 2)
    for m in re.finditer(r"(?i)not implemented", text):
        if m.start() < opening or any(a <= m.start() < b for a, b in spans):
            continue
        line_start = text.rfind("\n", 0, m.start()) + 1
        if text.startswith("|", line_start):
            end = text.find("\n", m.start())
            block = text[line_start : end if end >= 0 else None]
        else:
            start = text.rfind("\n\n", 0, m.start()) + 2
            end = text.find("\n\n", m.start())
            block = text[start : end if end >= 0 else None]
        yield text.count("\n", 0, m.start()) + 1, m.start(), block


def claim_samples(text: str) -> list[tuple[int, int, str]]:
    """Each claim's sample, once for a block holding several claims: (line, code, source)."""
    seen = set()
    samples = []
    for line, _, block in claims(text):
        if block in seen:
            continue
        seen.add(block)
        for code, source in SAMPLE.findall(block):
            samples.append((line, int(code), source.replace("\\n", "\n")))
    return samples


def claim_errors(name: str, text: str, catalogue_set: set[int]) -> list[str]:
    errors = []
    for line, at, block in claims(text):
        after = block[block.index(text[at : at + 17]) :] if text[at : at + 17] in block else block
        sample = SAMPLE.search(after)
        if not sample:
            errors.append(f"{name}:{line}: a not-implemented claim carries no refused sample")
        elif int(sample[1]) not in catalogue_set:
            errors.append(
                f"{name}:{line}: its sample's problem {sample[1]} is not in the catalogue"
            )
    return errors


BOUNDS = re.compile(
    r"(?:from )?(?P<low>-?\d+) to (?P<high>-?\d+)|(?P<from>\d+) or more|from (?P<start>\d+)\b|"
    r"(?P<any>any whole number)"
)


def bounds(text: str) -> tuple[int, int | None] | None:
    """The first whole range a statement gives: (low, high or None for no bound)."""
    m = BOUNDS.search(text)
    if not m:
        return None
    if m["low"] is not None:
        return int(m["low"]), int(m["high"])
    if m["any"]:
        return 0, None
    return int(m["from"] or m["start"]), None


# Where an option the Limits table names without an owner is read.
TEXT_CONTEXTS = ("text", "paragraph", "composition", "paragraph box")


def matrix_bounds(rows, prop: str, contexts) -> list[tuple[str, tuple]]:
    """The whole range each matrix row of `prop` in one of `contexts` states."""
    found = []
    for row_context, row_prop, expected, _ in rows:
        if row_prop != prop or row_context not in contexts:
            continue
        b = bounds(expected)
        if b is not None and re.search(r"whole [nN]umber", expected):
            found.append((row_context, b))
    return found


def limit_errors(text: str, rows) -> list[str]:
    """Each option a Limits row names, with its owner where the row gives one (`a cell's
    `span``, `of a `\\font``, `of text`), states the range its matrix rows state."""
    errors = []
    start = text.index("\n### Limits\n")
    first = text.count("\n", 0, start) + 1
    section = text[start : text.find("\n#", start + 1)]
    for _, header, body in tables(section):
        if header[:2] != ["Limit", "Value"]:
            continue
        for at, row in body:
            names, values = row[0].split(";"), re.sub(r"\([^)]*\)", "", row[1]).split(";")
            for named, value in zip(names, values):
                owner = re.search(r"of a `\\([a-z-]+)`|(?:^|\s)(?:A |a )?([a-z]+)'s `", named)
                if owner:
                    contexts = (owner[1] or owner[2],)
                    if contexts == ("paginate",):
                        contexts = ("frame",)
                else:
                    contexts = TEXT_CONTEXTS
                stated = bounds(value)
                for option in re.findall(r"`([a-z][a-z-]*)`", named):
                    for row_context, b in matrix_bounds(rows, option, contexts):
                        if stated != b:
                            errors.append(
                                f"docs/LANGUAGE.md:{first + at - 1}: the Limits table gives"
                                f" `{option}` {stated}, the value matrix's {row_context} row {b}"
                            )
    return errors


def top_fields(inside: str) -> list[str]:
    """The fields of one C initializer as written, split at its top-level commas."""
    fields, depth, at, start = [], 0, 0, 0
    while at < len(inside):
        c = inside[at]
        if c == '"':
            at += 1
            while inside[at] != '"':
                at += 2 if inside[at] == "\\" else 1
        elif inside.startswith("/*", at):
            at = inside.index("*/", at) + 1
        elif c in "({[":
            depth += 1
        elif c in ")}]":
            depth -= 1
        elif c == "," and depth == 0:
            fields.append(inside[start:at].strip())
            start = at + 1
        at += 1
    fields.append(inside[start:].strip())
    return fields


def matrix_range_errors(matrix: str) -> list[str]:
    """Every whole range a matrix row states is proved by refused samples just outside it: below
    a low bound above 0, and above a high one; and no whole number it refuses lies inside it."""
    errors = []
    for inside in catalogue.matrix_initializers(matrix) or []:
        context, prop, expected = catalogue.c_fields(inside)[:3]
        fields = top_fields(inside)
        if not re.search(r"whole [nN]umber", expected or "") or len(fields) < 10:
            continue
        b = bounds(expected)
        if b is None:
            continue
        # A bound the context sets (a PDF's page count, a table's rows) refuses whole numbers the
        # stated range holds.
        contextual = re.search(r"\b(?:at most its|within)\b", expected or "")
        inside_refused = [
            int(n)
            for n in re.findall(r'"(-?\d+)"', fields[9])
            if not contextual and b[0] <= int(n) and (b[1] is None or int(n) <= b[1])
        ]
        if inside_refused:
            errors.append(
                f"src/value_matrix.c: the {context} row's {prop} states {b} yet refuses"
                f" {', '.join(map(str, inside_refused))}"
            )
        need = ([b[0] - 1] if b[0] > 0 else []) + ([b[1] + 1] if b[1] is not None else [])
        absent = [n for n in need if not re.search(rf"(?<![\d.]){n}(?![\d.%])", fields[9])]
        if absent:
            errors.append(
                f"src/value_matrix.c: the {context} row's {prop} states {b} and refuses no"
                f" {' or '.join(map(str, absent))}"
            )
    return errors


# What a form row may write instead of naming each option: a family by its prefix, or every
# option a value matrix context lists (a command's text properties).
FAMILIES = {"wrap options": "wrap", "path options": "path-"}
CONTEXT_FAMILIES = {
    "character properties": ("text", "named text"),
    "text properties": ("text", "named text"),
    "paragraph properties": ("text", "named text", "paragraph", "composition", "paragraph box"),
    "text, paragraph and composition properties": (
        "text",
        "named text",
        "paragraph",
        "composition",
    ),
    "any properties": (
        "text",
        "named text",
        "paragraph",
        "composition",
        "paragraph box",
        "object style",
    ),
}
# A form row's cell naming the options of another command.
OPTIONS_OF = re.compile(r"the options of `\\([a-z-]+)`")
# Rows whose options are not a fixed list: a \let's are the names it declares.
OPEN_FORMS = ("let",)


def form_segments(first: str, commands: list[str], cell: str) -> dict[str, str]:
    """What a form row's Options cell gives each of its commands. In a row of parts (`\\figure` +
    `\\caption`) what comes before any command named is the first's; in a row of alternatives
    (`\\link`, `\\ref`) it is every command's; `\\x`: or `\\x` also adds x's own, and "a caption"
    is the caption's. A parenthesis of words alone, (`row`, `column`), lists values.
    tests/language_claims.mjs reads the rows alike."""
    cell = cell.replace("a caption ", "`\\caption`: ")
    cell = re.sub(r"\((?:`[a-z-]+`(?:, )?)+\)", "", cell)
    parts = re.split(r"`\\([a-z-]+)`(?::| also)", cell)
    given = {
        command: "" if " + " in first and position else parts[0]
        for position, command in enumerate(commands)
    }
    for k in range(1, len(parts), 2):
        if parts[k] in given:
            given[parts[k]] += " " + parts[k + 1]
    return given


def written_options(text: str, takes: set[str], by_context, options) -> set[str]:
    """The options a form row's text names for one command, families expanded to the command's
    own options among them."""
    written: set[str] = set()
    for span in re.findall(r"`([^`]*)`", text):
        for part in re.split(r",\s*| or ", span):
            name = re.match(r"([a-z][a-z0-9-]*)", part.strip())
            if name:
                written.add(name[1])
    prose = re.sub(r"`[^`]*`", "", text)
    for family, prefix in FAMILIES.items():
        if family in prose:
            written |= {o for o in takes if o.startswith(prefix)}
    for family, contexts in CONTEXT_FAMILIES.items():
        if family in prose:
            for context in contexts:
                written |= by_context.get(context, set()) & takes
    for other in OPTIONS_OF.findall(text):
        written |= options.get(other, set())
    if "the colour's parts" in prose:
        written |= {
            o
            for o in takes
            if o in ("r", "g", "b", "c", "m", "y", "k", "l", "a", "gray", "spot", "fallback")
        }
    return written


def form_errors(text: str) -> list[str]:
    _, options, rows, errors = catalogue.command_options()
    if errors:
        return errors
    by_context: dict[str, set[str]] = {}
    for context, prop, _, _ in rows:
        by_context.setdefault(context, set()).add(re.split(r"[.\[]", prop)[0])
    for _, header, body in tables(text):
        if header[:3] != ["Command", "Options", "Meaning"]:
            continue
        for at, row in body:
            commands = [c for c in re.findall(r"`\\([a-z-]+)", row[0]) if c in options]
            for command, given in form_segments(row[0], commands, row[1]).items():
                if command in OPEN_FORMS:
                    continue
                takes = options[command]
                written = written_options(given, takes, by_context, options)
                for option in sorted(takes - written):
                    errors.append(
                        f"docs/LANGUAGE.md:{at}: \\{command}'s form row lacks `{option}`, which"
                        " it takes"
                    )
    return errors


def errors(root: Path = ROOT) -> list[str]:
    catalogue_set = catalogue_codes((root / "protocol/problems.txt").read_text())
    language = (root / "docs/LANGUAGE.md").read_text()
    matrix = (root / "src/value_matrix.c").read_text()
    rows = catalogue.matrix_rows(matrix) or []
    found = refusal_code_errors("docs/LANGUAGE.md", language, catalogue_set)
    found += claim_errors("docs/LANGUAGE.md", language, catalogue_set)
    found += limit_errors(language, rows)
    found += matrix_range_errors(matrix)
    found += form_errors(language)
    return found


if __name__ == "__main__":
    reported = errors()
    for error in reported:
        print(error)
    raise SystemExit(1 if reported else 0)
