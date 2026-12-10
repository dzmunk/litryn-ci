# da audited provenance

- Snapshot: CTAN-2026.02.21 (upstream branch), commit `bf00fcd3fda64ff2d4325744083b6c97b9f02755`.
- Pattern version: 2011-01-11. Author: Frank Jensen.
- Licence selected: MIT. Permission comes from the core language file, not the collection umbrella.
- Typesetting minima: left 2, right 2, in matching-symbol/EGC units.
- Exact aliases: `da` only. No regional fallback.
- Exceptions: none declared/retained; no Danish exception file is invented.

## Retained upstream inputs

- `hyph-utf8/tex/generic/hyph-utf8/patterns/tex/hyph-da.tex`
  SHA-256 `23e0a50f0c20d632be06f973e700323463961eac737bb14f6c3787675a4f5575`.
- `hyph-utf8/tex/generic/hyph-utf8/patterns/txt/hyph-da.pat.txt`
  SHA-256 `a093ef99375717fe34d261b05d2fdc8e64f8a9f741578c020204374f4c39a20c`.

All five retained files were also compared byte-for-byte with the CTAN 2026-02-21
archive recorded in the root manifest. No local upstream edits. Core TeX metadata
is audit evidence only; the generator reads the plain pattern/exception files.

## Retained licence notice

Copyright (C) 1994 Frank Jensen

Permission is hereby granted, free of charge, to any person
obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without
restriction, including without limitation the rights to use,
copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

## Matching audit

The alphabet is the exact union of non-digit/non-boundary pattern symbols:
ASCII a–z plus å, æ, ø.
The manifest lists every identity and one-scalar uppercase equivalence numerically.
ASCII A–Z map to a–z; Å/Æ/Ø map to å/æ/ø.
There is no locale, general case-folding or normalization dependency.
Exceptions override pattern scores, with the declared minima applied afterwards.

Generated table counts, depth, SHA-256 and compiler version are in `../manifest.json`.
The generated C includes this notice. Distributors must retain these notices with
the compiled data; a future update requires a fresh per-language audit.
