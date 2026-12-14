"""Offline pin checks; optional JSONL/schema comparison of completed probe runs."""

import hashlib
import json
from pathlib import Path
import sys

root = Path(__file__).resolve().parent
manifest = json.loads((root / "manifest.json").read_text())
assert manifest["utf8proc"] == "2.12.0" and manifest["unicode"] == "18.0.0"
assert manifest["commit"] == "79cdd5ab40c79afa559f689ffc13b76812dee1ac"
assert manifest["uax29_revision"] == 49
for record in manifest["files"]:
    if record.get("upstream_file"):
        assert (
            record["url"] == "https://www.unicode.org/Public/18.0.0/ucd/" + record["upstream_file"]
        )
    if record["path"]:
        data = (root / record["path"]).read_bytes()
        assert hashlib.sha256(data).hexdigest() == record["sha256"], record["path"]
assert "GraphemeBreakTest-18.0.0.txt" in (root / "data/GraphemeBreakTest.txt").read_text()
assert "final" in (root / "data/ReadMe.txt").read_text().lower()
sheen = root.parent.parent / "dependencies/sheenbidi"
sb = json.loads((sheen / "manifest.json").read_text())
assert sb["unicode"] == manifest["unicode"] and sb["litryn_patch"] == "unicode-18.0.0"
assert sb["version"] == "3.0.0" and sb["uax9_revision"] == 52
assert sb["commit"] == "cfe430e7375a7845b679adae9d51dac6deaa8858"
for name, digest in sb["sha256"].items():
    assert hashlib.sha256((sheen / name).read_bytes()).hexdigest() == digest, name
for record in sb["unicode_inputs"]:
    assert record["url"].startswith("https://www.unicode.org/Public/18.0.0/")
    assert hashlib.sha256((sheen / record["path"]).read_bytes()).hexdigest() == record["sha256"]
for tag in ("JURC", "PCUN", "SEAL"):
    assert "SBScript" + tag in (sheen / "Headers/SheenBidi/SBScript.h").read_text()
    assert "SBScript" + tag in (sheen / "Source/Data/ScriptLookup.c").read_text()
assert "SBScriptCHIS" not in (sheen / "Headers/SheenBidi/SBScript.h").read_text()
# Independent line-break backend proof: final UCD, exact patched runtime and tools.
unibreak = root.parent.parent / "dependencies/libunibreak"
lb = json.loads((unibreak / "manifest.json").read_text())
assert lb["commit"] == "bc89397f374af46dfd4870fb19aa44ae0a609a93"
assert lb["upstream_unicode"] == "17.0.0" and lb["upstream_uax14_revision"] == 55
assert lb["unicode"] == manifest["unicode"] == "18.0.0"
assert lb["uax14_revision"] == manifest["uax14_revision"] == 57
assert lb["litryn_patch"] == "unicode-18.0.0-uax14-57"
for record in lb["files"]:
    assert (
        hashlib.sha256((unibreak / record["path"]).read_bytes()).hexdigest() == record["sha256"]
    ), record["path"]
    if record["classification"] == "UPSTREAM UNMODIFIED":
        assert record["sha256"] == record["upstream_sha256"]
for record in lb["unicode_inputs"]:
    assert record["url"].startswith("https://www.unicode.org/Public/18.0.0/ucd/")
    assert hashlib.sha256((unibreak / record["path"]).read_bytes()).hexdigest() == record["sha256"]
corpus = (root / "data/LineBreakTest.txt").read_text()
assert "LineBreakTest-18.0.0.txt" in corpus
lb_vectors = [
    line.split("#")[0] for line in corpus.splitlines() if line.strip() and not line.startswith("#")
]
lb_counts = {
    "vectors": len(lb_vectors),
    "positions": sum(v.count("÷") + v.count("×") for v in lb_vectors),
    "allowed": sum(v.count("÷") for v in lb_vectors),
}
assert (
    lb_counts
    == manifest["linebreak_corpus"]
    == {"vectors": 19346, "positions": 80131, "allowed": 32021}
)
print("PASS: Unicode 18 UAX14/57 pins; 19346 vectors, 80131 positions (runtime probe separate)")
vectors = [
    line
    for line in (root / "data/GraphemeBreakTest.txt").read_text().splitlines()
    if line.strip() and not line.lstrip().startswith("#")
]
assert len(vectors) == 853
positions = sum(line.split("#")[0].count("÷") + line.split("#")[0].count("×") for line in vectors)
assert positions == 3061
assert sum(line.split("#")[0].count("×") for line in vectors) == 661
assert manifest["grapheme_corpus"] == {"vectors": 853, "positions": 3061, "nonbreaks": 661}
print("PASS: exact vendored SHA-256 pins; 853 official vectors, 3061 boundary positions")
if len(sys.argv) in (2, 3):
    platforms_only = len(sys.argv) == 3 and sys.argv[2] == "--platforms-only"
    assert len(sys.argv) == 2 or platforms_only
    logs = Path(sys.argv[1])

    def rows(name):
        return [json.loads(line) for line in (logs / name).read_text().splitlines()]

    reference = rows("gcc.jsonl")
    mapping = rows("mapping.jsonl")
    assert len(reference) == 16 and reference[0] == {
        "test": "official",
        "unicode": "18.0.0",
        "backend": "2.12.0",
        "vectors": 853,
        "positions": 3061,
        "nonbreaks": 661,
        "allocations": 0,
    }
    for platform in ("clang", "wasm", "san"):
        actual = rows(platform + ".jsonl")
        assert len(actual) == len(reference)
        for a, b in zip(actual, reference):
            assert {
                k: v for k, v in a.items() if k not in ("median_ms", "clock_ticks_per_second")
            } == {k: v for k, v in b.items() if k not in ("median_ms", "clock_ticks_per_second")}
        assert rows(platform + "-mapping.jsonl") == mapping
    assert mapping[-1] == {
        "test": "mapping",
        "fixtures": 44,
        "applied_variants": 286,
        "cluster_interiors": 233,
        "scalar_piece_splits": 122,
        "invalid_suffix": True,
    }
    assert (
        len(mapping) == 44
    )  # 43 successful planner fixtures + summary; one rejection separately asserted.
    assert next(r for r in mapping if r.get("witness") == "ri_merge")["seam_boundary"] is False
    if platforms_only:
        print("PASS: native/Wasm/sanitizer corpus counts and mapping identical")
        raise SystemExit(0)
    browser = json.loads((logs / "browser.json").read_text())["cases"]["deletionProbe"]
    assert len(browser["samples"]) == 6 and not browser["consoleProblems"]
    for row in browser["samples"]:
        assert [v["type"] for v in row["order"]] == ["keydown", "beforeinput", "keyup"]
        event = row["order"][1]
        expected = "deleteContentBackward" if row["key"] == "Backspace" else "deleteContentForward"
        assert event["inputType"] == expected and event["defaultPrevented"] and event["cancelable"]
        assert event["data"] is None and not event["isComposing"] and event["isTrusted"]
    print("PASS: native/Wasm/sanitizer counts and mapping identical; six actual browser intentions")
if len(sys.argv) > 3:
    raise SystemExit("usage: python3 tests/unicode/audit.py [LOG_DIRECTORY [--platforms-only]]")
