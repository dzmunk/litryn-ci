# Audited compiled hyphenation resources

Only US English and Danish are retained from upstream
[tex-hyphen](https://github.com/hyphenation/tex-hyphen), snapshot branch
`CTAN-2026.02.21`, pinned to commit
`bf00fcd3fda64ff2d4325744083b6c97b9f02755`. This is a branch snapshot, not a Git tag;
the commit, never the moving branch, is the acquisition authority. The five files
also match the [CTAN 2026-02-21 release](https://ctan.org/pkg/hyph-utf8) archive
byte-for-byte. Its acquisition URL/hash are recorded in `manifest.json`.

| Pack | Exact alias | Version | Minima | Selected licence |
| --- | --- | --- | --- | --- |
| [en-us](en-us/PROVENANCE.md) | `en-us` | 2005-05-30 | 2 / 3 | Kuiken notice-preserving permission |
| [da](da/PROVENANCE.md) | `da` | 2011-01-11 | 2 / 2 | MIT (one of the alternatives offered by the author) |

The core `.tex` files contain the language-specific notices and metadata. They are
retained unchanged as evidence, never parsed by the runtime or generator. Plain
`.pat.txt` and the English `.hyp.txt` are generator inputs. Danish declares no
exception file. No umbrella-licence inference or full pattern corpus is used.
Per-language provenance contains the complete applicable notices; retain these
when redistributing generated/compiled data. Generated C includes the notices too.

`manifest.json` records source paths/hashes, commit, aliases, alphabet, explicit
one-scalar case map, minima, compiler version, table counts and generated hashes.
Files under `upstream/` are exact copies. `generated.inc` is separate, deterministic
Litryn output; never hand-edit it. Ordinary C builds include only this generated
storage and use no Python, TeX, resource installation, filesystem or network.

Explicit offline maintenance:

```sh
python3 tools/compile_hyphenation.py          # regenerate and update derived hashes
python3 tools/compile_hyphenation.py --check  # regenerate in memory and compare
python3 tools/test_compile_hyphenation.py    # malformed input/table/drift controls
```

`--audit` verifies source/generated hashes without regeneration and is part of
`tools/validate.py modules`. The focused `hyphenation_liang` profile also runs
`--check`, negative controls, real-provider tests and optimizer integration.
No CMake configure/build step invokes the compiler.

Updates require a fresh per-language metadata/licence/minima/case-map review,
explicit upstream commit and hashes, deterministic regeneration, source-pattern
oracle comparison and native/Wasm validation. Do not track latest upstream data.
See [the provider contract](../../docs/HYPHENATION_LIANG.md).
