"""Validate production/full-pair kernel JSONL; no integrated-edit latency inference."""

import json
import math
from pathlib import Path
import statistics
import sys

rows = [json.loads(line) for line in Path(sys.argv[1]).read_text().splitlines()]
assert len(rows) == 6120  # (1 small + 12 sized + 1 fragmented + 3 stateful) * 5 * 2 * 4 * 9
by_case = {}
counts = [
    "outcome",
    "decoded",
    "old_scalars",
    "survivor_scalars",
    "spans",
    "fragments",
    "state_bytes",
    "allocations",
    "copies",
]
for row in rows:
    assert math.isfinite(row["ms"]) and row["ms"] >= 0
    for key in counts + ["old_calls", "survivor_calls", "traversed", "decoded_scalars"]:
        assert type(row[key]) is int and row[key] >= 0
    assert row["allocations"] == row["copies"] == 0
    assert row["mode"] in range(4) and row["sample"] in range(9)
    assert row["traversal_observed"] == (row["mode"] in (1, 2))
    key = (row["family"], row["bytes"], row["position"], row["backward"])
    by_case.setdefault(key, {}).setdefault(row["mode"], []).append(row)
report = []
for key, modes in by_case.items():
    assert set(modes) == set(range(4))
    for mode, samples in modes.items():
        assert sorted(r["sample"] for r in samples) == list(range(9))
        assert all(
            {k: r[k] for k in counts} == {k: modes[0][0][k] for k in counts} for r in samples
        )
        assert all(
            r["old_calls"] == samples[0]["old_calls"]
            and r["survivor_calls"] == samples[0]["survivor_calls"]
            for r in samples
        )
        assert samples[0]["old_calls"] <= modes[0][0]["old_calls"]
        assert samples[0]["survivor_calls"] <= modes[0][0]["survivor_calls"]
    for field in ["traversed", "decoded_scalars"]:
        assert modes[1][0][field] == modes[2][0][field]
    for a, b in [(0, 1), (2, 3)]:
        for field in ["old_calls", "survivor_calls"]:
            assert modes[a][0][field] == modes[b][0][field]
    result = {"case": key, "modes": []}
    for mode, samples in sorted(modes.items()):
        first = next(r for r in samples if r["sample"] == 0)
        result["modes"].append(
            {
                "mode": mode,
                "implementation": [
                    "full_pair",
                    "full_pair_observed",
                    "production_observed",
                    "production",
                ][mode],
                "first_ms": first["ms"],
                "median_ms": statistics.median(r["ms"] for r in samples if r["sample"] != 0),
                "work": {k: first[k] for k in counts + ["old_calls", "survivor_calls"]},
                "traversed": first["traversed"] if mode in (1, 2) else None,
                "decoded_scalars": first["decoded_scalars"] if mode in (1, 2) else None,
            }
        )
    report.append(result)
print(json.dumps(report, indent=2))
