#!/usr/bin/env python3
"""Check project-owned Markdown links and anchors, that each owning contract names its whole
public surface, that LANGUAGE's Limits table holds every bound a problem states, and that the
editor controls the documents name exist: EDITOR_GUIDE's bold names are what the editor shows,
EDITOR_APP's control hooks are the app's, and a menu path names an item of that menu. Offline."""

from pathlib import Path
import re
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parents[1]


def anchors(text):
    result = set(re.findall(r'<a\s+(?:name|id)=["\']([^"\']+)', text))
    counts = {}
    for heading in re.findall(r"^#{1,6}\s+(.+?)\s*#*$", text, re.M):
        slug = re.sub(r"[^\w\- ]", "", heading.lower()).replace(" ", "-")
        count = counts.get(slug, 0)
        result.add(slug + (f"-{count}" if count else ""))
        counts[slug] = count + 1
    return result


# Every file the public surface and the limits are derived from (besides the contracts under docs/).
SOURCES = (
    "src/publishing.c",
    "src/publishing_values.c",
    "src/publishing_styles.c",
    "src/publishing_objects.c",
    "src/publishing_tree.c",
    "src/publishing_place.c",
    "src/publishing_instances.c",
    "src/publishing_layers.c",
    "src/publishing_expand.c",
    "src/publishing_pages.c",
    "src/publishing_columns.c",
    "src/publishing_page_layout.c",
    "src/publishing_page_text.c",
    "src/publishing_warnings.c",
    "src/publishing_off_page.c",
    "src/publishing_names.c",
    "src/publishing_left_out.c",
    "src/publishing_plans.c",
    "src/publishing_page_plans.c",
    "src/publishing_box_plans.c",
    "src/publishing_tree_plans.c",
    "src/command_names.c",
    "src/root_declaration.h",
    "src/typography.c",
    "src/typography_blocks.c",
    "src/typography_figure.c",
    "src/typography_generated.c",
    "src/typography_native.c",
    "src/typography_styles.c",
    "src/typography_table.c",
    "cli/compile_command.c",
    "tools/publish.mjs",
    "apps/editor/src/index.html",
    "apps/editor/host/project_profile.mjs",
    "apps/editor/host/project.mjs",
    "apps/publishing/client.mjs",
    "protocol/problems.txt",  # The bounds the Limits table holds (limit_errors).
)


def read(name):
    return (ROOT / name).read_text()


def quoted(text):
    return re.findall(r'"([a-z0-9-]+)"', text)


def surface():
    """The public surface, derived from its owners. Each name needs a code span in its contract."""
    publishing = "".join(read(name) for name in SOURCES if name.startswith("src/publishing"))
    html = read("apps/editor/src/index.html")
    client = read("apps/publishing/client.mjs")
    profile = read("apps/editor/host/project_profile.mjs")
    project = read("apps/editor/host/project.mjs")
    commands = re.findall(r'\bC\("([a-z-]+)"', read("src/command_names.c"))
    commands += quoted(read("src/root_declaration.h"))
    commands += re.findall(r'strcmp\((?:command|child), "([a-z-]+)"\)', publishing)
    tables = re.findall(r"names\[\] = \{(.*?)\}", publishing, re.S)
    typography = "".join(read(name) for name in SOURCES if name.startswith("src/typography"))
    tables += re.findall(r"keys\[\] = \{(.*?)\}", typography, re.S)
    fields = quoted(" ".join(tables))
    fields += re.findall(r"^\| [a-z][^|]* \| `([a-z.-]+)`", read("docs/VALUE_MATRIX.md"), re.M)
    methods = client[client.index("version: SDK_VERSION,", client.index("connectPublishing")) :]
    mutations = client[client.index("commandFields = {") :].split("\n};")[0]
    sdk = re.findall(r"^    '?([a-z-]+)'?:", mutations, re.M)
    sdk += re.findall(r"^        ([a-zA-Z]+): \(", methods, re.M)
    sdk += ["createNativePublishing", "createBrowserPublishing", "nextCommand", "reveal"]
    keys = profile[profile.index("const profile = json({") :].split("\n    });")[0]
    manifest = project[project.index("keys(manifest, [") :].split("]")[0]
    named = {
        "construct": [f"\\{name}" for name in commands],
        "field": fields,
        "compile flag": re.findall(r'"(--[a-z-]+|-o)"', read("cli/compile_command.c")),
        "SDK operation": sdk,
        "publish flag": re.findall(r"'(--[a-z-]+)'", read("tools/publish.mjs")),
        "project command": ["pack", "unpack", "extract-source"],
        "profile field": re.findall(r"^\s+([a-zA-Z]+):", keys, re.M) + ["format", "version"],
        "manifest field": re.findall(r"'([a-z]+)'", manifest),
        "control": re.findall(r'<(?:button|select|input|textarea)\b[^>]*?\bid="([^"]+)"', html),
    }
    for attribute in ("command", "menu-command", "workspace-view", "mode", "setting"):
        named["control"] += re.findall(rf'data-{attribute}="([^"]+)"', html)
    return named


# The contract that names each kind of public name.
OWNERS = {
    "construct": ("docs/LANGUAGE.md",),
    "field": ("docs/LANGUAGE.md", "docs/VALUE_MATRIX.md"),
    "compile flag": ("docs/PUBLISHING_SDK.md",),
    "SDK operation": ("docs/PUBLISHING_SDK.md",),
    "publish flag": ("docs/PUBLISHING_SDK.md",),
    "project command": ("docs/PUBLISHING_SDK.md",),
    "profile field": ("docs/PUBLISHING_SDK.md",),
    "manifest field": ("docs/PUBLISHING_SDK.md",),
    "control": ("docs/EDITOR_APP.md",),
}


def surface_errors():
    """A name its contract does not record fails; `prefix-*` covers a family of controls."""
    errors = []
    for kind, names in surface().items():
        spans = set()
        for owner in OWNERS[kind]:
            spans |= set(re.findall(r"`([^`\n]+)`", read(owner)))
        # A construct may be spelled with its arguments, as `\\paginate{...}`.
        spans |= {re.split(r"[({\[]", span)[0] for span in spans if span.startswith("\\")}
        prefixes = tuple(span[:-1] for span in spans if span.endswith("-*"))
        for name in sorted(set(names)):
            if name not in spans and not (kind == "control" and name.startswith(prefixes)):
                errors.append(f"{OWNERS[kind][0]}: {kind} `{name}` is not recorded")
    return errors


def ui_text(root=ROOT):
    """What the editor can show: its source's string literals and markup text (never comments or
    tests), the bundled documents' text, the problems' messages and what mends them, as the language
    service names it. A string with `${…}` or `{name}` holes matches any filling."""
    from current_state import comments_c

    strings, documents = [], []
    for name in subprocess_list(root, "apps/editor/src") + subprocess_list(root, "examples"):
        path = Path(name)
        if ".test." in path.name or "test" in path.stem.split(".")[-1]:
            continue
        if path.suffix in {".ts", ".mjs", ".js"}:
            source = (root / name).read_text()
            strings += [
                source[a + 1 : b - 1]
                for a, b in comments_c(source, strings=True, chars=False)
                if source[a] in "'\"`"
            ]
        elif path.suffix in {".html", ".json", ".litryn"}:
            # An example may hold bytes that are not UTF-8 (examples/kept-bytes.litryn).
            text = (root / name).read_bytes().decode("utf-8", "replace")
            text = re.sub(r"(?s)<!--.*?-->", " ", text)
            documents.append(re.sub(r"(?m)^[ \t]*-- .*$", " ", text))
    documents.append((root / "protocol/problems.txt").read_text())
    for name in subprocess_list(root, "app/language_fix.c"):
        for title in re.findall(r'"((?:[^"\\\n]|\\.)+)"', (root / name).read_text()):
            # A name goes in for each `%s`, and after a title that is left open.
            strings.append(title.replace("%s", "${}") + ("${}" if title[-1] in " \\" else ""))
    code = "\n".join(strings)
    # A template's holes, innermost first, become one mark; a string's `\\` is one backslash.
    while True:
        holed = re.sub(r"\$\{[^{}]*\}|\{[a-zA-Z_]+\}", "\0", code)
        if holed == code:
            break
        code = holed
    code = code.replace("\\\\", "\\")
    text = code + "\n" + "\n".join(documents)
    shown = text + "\n" + re.sub(r"\s+", " ", re.sub(r"<[^>]+>", " ", text))
    templates = [
        re.compile(".*".join(re.escape(piece) for piece in literal.split("\0")))
        for literal in code.split("\n")
        if "\0" in literal and len(literal.replace("\0", "")) > 3
    ]
    return shown, templates


def menu_bar(root=ROOT):
    """Each menu's item labels, read through the command definitions; None for an item whose
    label is built where this cannot read it."""
    names = subprocess_list(root, "apps/editor/src")
    source = "\n".join(
        (root / n).read_text()
        for n in names
        if n.endswith(".ts") and not n.endswith(("test.ts", "/menus.ts"))
    )
    menus = (root / "apps/editor/src/commands/menus.ts").read_text()
    bar = {}
    for menu in re.finditer(r"label: '([^']+)',\s*test: '[^']+',\s*items: \[(.*?)\]", menus, re.S):
        labels = []
        for item in re.findall(r"'([a-z][a-z0-9.-]+)'", menu.group(2)):
            found = None
            for use in re.finditer("'" + re.escape(item) + "'", source):
                found = re.match(
                    r"[\s,]*(?:'[a-z0-9.-]*',\s*)*(?:label: |title: )?['`]([A-Z][^'`\n]*)['`]",
                    source[use.end() : use.end() + 300],
                )
                if found:
                    break
            labels.append(found.group(1) if found else None)
        bar[menu.group(1)] = labels
    return bar


def ui_name_errors(root=ROOT):
    """EDITOR_GUIDE's bold names (menu paths split at → and ›) are what the editor shows, and each
    hook in EDITOR_APP's GUI controls table is one the app's source holds."""
    shown, templates = ui_text(root)

    bar = menu_bar(root)

    def is_shown(name):
        return name in shown or any(t.fullmatch(name) for t in templates)

    def path_errors(where, path):
        parts = [part.strip().rstrip(":.") for part in re.split(r"\s*[→›]\s*", path)]
        return [
            f"{where}: the editor shows no **{part}**"
            for part in parts
            if part and not is_shown(part)
        ]

    errors = []
    guide = (root / "docs/EDITOR_GUIDE.md").read_text()
    guide = re.sub(r"(?ms)^```.*?^```", lambda m: re.sub(r"[^\n]", "", m.group(0)), guide)
    for match in re.finditer(r"\*\*(?=\S)((?:(?!\n\s*\n)[^*])+?)(?<=\S)\*\*", guide):
        line = guide.count("\n", 0, match.start()) + 1
        errors += path_errors(f"docs/EDITOR_GUIDE.md:{line}", " ".join(match.group(1).split()))
    for document in sorted((root / "docs").glob("*.md")):
        text = re.sub(
            r"(?ms)^```.*?^```", lambda m: re.sub(r"[^\n]", "", m.group(0)), document.read_text()
        )
        for path in re.finditer(r"\b([A-Z][a-z]+) [→›] ", text):
            items = bar.get(path.group(1))
            if not items or None in items:
                continue
            after = " ".join(re.sub(r"[*`]", "", text[path.end() : path.end() + 120]).split())
            if not any(after.startswith(item.rstrip("…")) for item in items):
                line = text.count("\n", 0, path.start()) + 1
                errors.append(
                    f"{document.relative_to(root)}:{line}: the {path.group(1)} menu has no **{re.split(r'[.,;:)]', after)[0][:40]}**"
                )
    contract = (root / "docs/EDITOR_APP.md").read_text()
    table = re.search(r"(?ms)^## GUI controls\n(.*?)(?=^## |\Z)", contract)
    source = "\n".join(
        (root / n).read_text()
        for n in subprocess_list(root, "apps/editor/src")
        if Path(n).suffix in {".ts", ".html", ".mjs", ".js", ".css"}
    )
    words = set(re.findall(r"[a-z][a-z0-9-]*(?:\.[a-z0-9-]+)*", source))
    for row in re.finditer(r"(?m)^\| (?!Control \||---)([^|\n]*)\|([^|\n]*)\|", table.group(1)):
        line = contract.count("\n", 0, table.start(1) + row.start()) + 1
        for hook in re.findall(r"`([a-z][a-z0-9-]*(?:\.[a-z0-9-]+)*(?:[-.]\*)?)`", row.group(2)):
            if hook.startswith("data-"):
                continue
            held = hook in words or (
                hook.endswith("*") and any(word.startswith(hook[:-1]) for word in words)
            )
            if not held:
                errors.append(f"docs/EDITOR_APP.md:{line}: the app holds no hook `{hook}`")
        for path in re.findall(r"[^|;,()]*[→›][^|;,()]*", re.sub(r"`[^`]*`", "", row.group(1))):
            errors += path_errors(f"docs/EDITOR_APP.md:{line}", path.strip())
    return errors


def subprocess_list(root, path):
    import subprocess

    return subprocess.run(
        ["git", "ls-files", path], cwd=root, check=True, capture_output=True, text=True
    ).stdout.split()


# Problems whose text states a range that bounds no count or depth of the language: a colour's
# channels, a file format's or PDF/X-4's own rules, a digest's digits, and the one root setup.
NOT_LIMITS = {
    "3008": "one root \\lua setup is a rule of meaning",
    "3059": "a colour channel's range",
    "3064": "an image format's header",
    "3226": "an ICC profile's version",
    "3232": "PDF/X-4's page size",
    "3233": "an ICC profile's version",
    "3414": "a SHA-256 digest's digits",
}
BOUND_WORDS = "one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve"
BOUND = re.compile(rf"\b(?:at most|up to|longer than) (?:[\d,]+|{BOUND_WORDS})\b|\b\d+ to [\d,]+\b")


def limit_errors():
    """Every problem whose text states a bound is in LANGUAGE's Limits table, by its code."""
    text = read("docs/LANGUAGE.md")
    start = text.index("\n### Limits\n")
    end = text.find("\n#", start + 1)
    table = set(re.findall(r"\b([2-4]\d{3})\b", text[start : end if end >= 0 else None]))
    errors = []
    for line in read("protocol/problems.txt").splitlines():
        problem = re.match(r"(\d{4}) (.*)", line)
        if problem and BOUND.search(problem[2]) and problem[1] not in table | set(NOT_LIMITS):
            errors.append(
                f"docs/LANGUAGE.md: problem {problem[1]} states a bound the Limits table lacks"
            )
    return errors


STATUS_BYTES = 100 * 1024
STATUS_LINE = 400


def status_errors():
    """STATUS is current state only: under 100 KB, no line (one capability row) over 400 characters;
    a row's detail belongs in its owning contract."""
    text = read("docs/STATUS.md")
    errors = []
    if len(text.encode()) > STATUS_BYTES:
        errors.append(f"docs/STATUS.md: {len(text.encode())} bytes, over {STATUS_BYTES}")
    for number, line in enumerate(text.splitlines(), 1):
        if len(line) > STATUS_LINE:
            errors.append(
                f"docs/STATUS.md:{number}: {len(line)} characters, over {STATUS_LINE}: {line[:60]}"
            )
    return errors


def main():
    import spec_checks

    errors = surface_errors() + limit_errors() + status_errors() + ui_name_errors()
    errors += spec_checks.errors()
    files = [*ROOT.glob("*.md"), *(ROOT / "docs").glob("*.md")]
    for file in files:
        text = file.read_text()
        text = re.sub(r"(?ms)^(```|~~~).*?^\1\s*$", "", text)
        for link in re.findall(r'\[[^\]]*\]\(([^\s)]+)(?:\s+"[^"]*")?\)', text):
            if re.match(r"[a-zA-Z][a-zA-Z0-9+.-]*:", link):
                continue
            name, _, anchor = unquote(link.strip("<>")).partition("#")
            target = file.parent / name if name else file
            if not target.exists():
                errors.append(f"{file.relative_to(ROOT)}: missing {link}")
            elif anchor and target.suffix == ".md" and anchor not in anchors(target.read_text()):
                errors.append(f"{file.relative_to(ROOT)}: missing anchor {link}")
    for error in errors:
        print(error)
    if errors:
        return 1
    print(
        f"PASS local links, anchors, public surface, limits, STATUS size and LANGUAGE's codes,"
        f" claims, ranges and forms in {len(files)} project documents"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
