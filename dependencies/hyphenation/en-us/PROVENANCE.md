# en-us audited provenance

- Snapshot: CTAN-2026.02.21 (upstream branch), commit `bf00fcd3fda64ff2d4325744083b6c97b9f02755`.
- Pattern version: 2005-05-30. Author: Gerard D.C. Kuiken.
- Licence selected: LicenseRef-Kuiken-notice. Permission comes from the core language file, not the collection umbrella.
- Typesetting minima: left 2, right 3, in matching-symbol/EGC units.
- Exact aliases: `en-us` only. No regional fallback.
- Exceptions: 14 exact folded words in hyph-en-us.hyp.txt.

## Retained upstream inputs

- `hyph-utf8/tex/generic/hyph-utf8/patterns/tex/hyph-en-us.tex`
  SHA-256 `f4ffcd96c5cbc886bdad23f95dcae8edc3cd3620eae62f7946eceda97c4e68f8`.
- `hyph-utf8/tex/generic/hyph-utf8/patterns/txt/hyph-en-us.pat.txt`
  SHA-256 `0f57318b878b132547ae92db39a6e1d1cf2a05d9008874955d6ecb910007a463`.
- `hyph-utf8/tex/generic/hyph-utf8/patterns/txt/hyph-en-us.hyp.txt`
  SHA-256 `5e785c27e151f878c312991d937b5582615b77737ab30bac413d5967d6aa21da`.

All five retained files were also compared byte-for-byte with the CTAN 2026-02-21
archive recorded in the root manifest. No local upstream edits. Core TeX metadata
is audit evidence only; the generator reads the plain pattern/exception files.

## Retained licence notice

Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken

Copying and distribution of this file, with or without modification,
are permitted in any medium without royalty provided the copyright
notice and this notice are preserved.

## Matching audit

The alphabet is the exact union of non-digit/non-boundary pattern symbols:
ASCII a–z.
The manifest lists every identity and one-scalar uppercase equivalence numerically.
ASCII A–Z map to a–z.
There is no locale, general case-folding or normalization dependency.
Exceptions override pattern scores, with the declared minima applied afterwards.

Generated table counts, depth, SHA-256 and compiler version are in `../manifest.json`.
The generated C includes this notice. Distributors must retain these notices with
the compiled data; a future update requires a fresh per-language audit.
