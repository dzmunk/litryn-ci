#!/usr/bin/env python3
"""Check project-owned Markdown links and anchors, and that docs/INVENTORY.md is whole, offline."""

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


def read(name):
    return (ROOT / name).read_text()


def quoted(text):
    return re.findall(r'"([a-z0-9-]+)"', text)


def surface():
    """The public surface, derived from its owners. Each name needs a code span in INVENTORY."""
    publishing = read("src/publishing.c")
    html = read("apps/editor/src/index.html")
    client = read("apps/publishing/client.mjs")
    profile = read("apps/editor/host/project_profile.mjs")
    project = read("apps/editor/host/project.mjs")
    commands = re.findall(r'X\("([a-z-]+)"', read("src/command_names.h"))
    commands += quoted(read("src/root_declaration.h"))
    commands += re.findall(r'strcmp\((?:command|child), "([a-z-]+)"\)', publishing)
    tables = re.findall(r"names\[\] = \{(.*?)\}", publishing, re.S)
    tables += re.findall(r"keys\[\] = \{(.*?)\}", read("src/typography.c"), re.S)
    fields = quoted(" ".join(tables))
    fields += re.findall(r"^\| [a-z ]+ \| `([a-z.-]+)`", read("docs/VALUE_MATRIX.md"), re.M)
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


def inventory_errors():
    """An item missing from the inventory fails; `prefix-*` covers a family of controls."""
    spans = set(re.findall(r"`([^`\n]+)`", read("docs/INVENTORY.md")))
    # A construct may be spelled with its arguments, as `\\paginate(text){...}`.
    spans |= {re.split(r"[({\[]", span)[0] for span in spans if span.startswith("\\")}
    prefixes = tuple(span[:-1] for span in spans if span.endswith("-*"))
    errors = []
    for kind, names in surface().items():
        for name in sorted(set(names)):
            if name not in spans and not (kind == "control" and name.startswith(prefixes)):
                errors.append(f"docs/INVENTORY.md: {kind} `{name}` is not recorded")
    return errors


def main():
    errors = inventory_errors()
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
    print(f"PASS local links, anchors and inventory in {len(files)} project documents")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
