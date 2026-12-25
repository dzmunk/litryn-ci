# Audited compiled hyphenation resources

Every language of upstream [tex-hyphen](https://github.com/hyphenation/tex-hyphen) (hyph-utf8)
whose patterns Litryn's matcher reads and whose licence admits it, from snapshot branch
`CTAN-2026.02.21`, pinned to commit `bf00fcd3fda64ff2d4325744083b6c97b9f02755`. This is a branch
snapshot, not a Git tag; the commit, never the moving branch, is the acquisition authority. The
retained files also match the [CTAN 2026-02-21 release](https://ctan.org/pkg/hyph-utf8) archive
byte-for-byte. Its acquisition URL/hash are recorded in `manifest.json`.

Each language's directory holds, under `upstream/`, its original `hyph-<tag>.tex` and the plain
`.pat.txt` (and `.hyp.txt`, where it has exceptions) that upstream generates from it, unchanged;
its `LICENSE`, the source's licence statement with its copyright; and its `NOTICE`: title,
version, authors, source commit and what the compiler left out. Where a statement only names a
licence, its full text is in `licences/`. Redistribute a pack with its LICENSE and NOTICE; the
browser app serves them in its LICENSES.txt, and each pack's `.tex` source and the compiler
beside the pack.

| Pack | Language | Version | Minima | Licence |
| --- | --- | --- | --- | --- |
| [af](af/NOTICE) | Afrikaans | 1.0 (September 2013) | 1 / 2 | [MIT](af/LICENSE) |
| [be](be/NOTICE) | Belarusian | 1.01 (October 2016) | 2 / 2 | [MIT](be/LICENSE) |
| [bg](bg/NOTICE) | Bulgarian | 21 October 2017 | 2 / 2 | [the file's own permission](bg/LICENSE) |
| [ca](ca/NOTICE) | Catalan | 1.11 15 July 2003 15:08:12 CET | 2 / 2 | [LPPL-1.3c](ca/LICENSE) |
| [cs](cs/NOTICE) | Czech | v3, 1995 | 2 / 3 | [GPL-2.0-or-later](cs/LICENSE) |
| [cy](cy/NOTICE) | Welsh | 1996 | 2 / 3 | [MIT](cy/LICENSE) |
| [da](da/NOTICE) | Danish | 2011-01-11 | 2 / 2 | [MIT](da/LICENSE) |
| [de-1901](de-1901/NOTICE) | German, traditional spelling | 2024-02-28 | 2 / 2 | [MIT](de-1901/LICENSE) |
| [de-1996](de-1996/NOTICE) | German, reformed spelling | 2024-02-28 | 2 / 2 | [MIT](de-1996/LICENSE) |
| [de-ch-1901](de-ch-1901/NOTICE) | German, traditional Swiss spelling | 2024-02-28 | 2 / 2 | [MIT](de-ch-1901/LICENSE) |
| [el-monoton](el-monoton/NOTICE) | Modern Greek, monotonic spelling | 5.0 | 1 / 1 | [MIT](el-monoton/LICENSE) |
| [el-polyton](el-polyton/NOTICE) | Modern Greek, polytonic spelling | 5.0 | 1 / 1 | [MIT](el-polyton/LICENSE) |
| [en-gb](en-gb/NOTICE) | English, British spelling | — | 2 / 3 | [MIT](en-gb/LICENSE) |
| [en-us](en-us/NOTICE) | English, American spelling | 2005-05-30 | 2 / 3 | [the file's own permission](en-us/LICENSE) |
| [eo](eo/NOTICE) | Esperanto | 1.0 1999-08-10 | 2 / 2 | [LPPL-1.3c](eo/LICENSE) |
| [es](es/NOTICE) | Spanish | 5.0 2019-09-24 | 2 / 2 | [MIT](es/LICENSE) |
| [et](et/NOTICE) | Estonian | — | 2 / 3 | [MIT](et/LICENSE) |
| [eu](eu/NOTICE) | Basque | June 2008 | 2 / 2 | [the file's own permission](eu/LICENSE) |
| [fi](fi/NOTICE) | Finnish | 2.2 | 2 / 2 | [the file's own permission](fi/LICENSE) |
| [fi-x-school](fi-x-school/NOTICE) | Finnish, school hyphenation | 1.0 2021-03-21 | 1 / 1 | [MIT](fi-x-school/LICENSE) |
| [fr](fr/NOTICE) | French | V2.13 2016/05/12 | 2 / 2 | [MIT](fr/LICENSE) |
| [fur](fur/NOTICE) | Friulan | 1.1 2012/04/10 | 2 / 2 | [MIT](fur/LICENSE) |
| [ga](ga/NOTICE) | Irish | 1.0 (2004-01-23:15:46:12 CST) | 2 / 3 | [MIT](ga/LICENSE) |
| [gl](gl/NOTICE) | Galician | 2.4 2010/04/23 | 2 / 2 | [Unlicense](gl/LICENSE) |
| [grc](grc/NOTICE) | Ancient Greek | 2016-05-12 | 1 / 1 | [MIT](grc/LICENSE) |
| [hr](hr/NOTICE) | Croatian | — | 2 / 2 | [the file's own permission](hr/LICENSE) |
| [hsb](hsb/NOTICE) | Upper Sorbian | 1997-03-22 | 2 / 2 | [LPPL-1.3c](hsb/LICENSE) |
| [hu](hu/NOTICE) | Hungarian | 2011-08-15 | 2 / 2 | [LGPL-2.1-only](hu/LICENSE) |
| [hy](hy/NOTICE) | Armenian | May 2010 | 1 / 2 | [LGPL-3.0-only](hy/LICENSE) |
| [ia](ia/NOTICE) | Interlingua | 0.2c 2005-06-28 | 2 / 2 | [LPPL-1.3c](ia/LICENSE) |
| [id](id/NOTICE) | Bahasa Indonesia, Indonesian | 1.3 19-SEP-1997 | 2 / 2 | [GPL-2.0-only](id/LICENSE) |
| [is](is/NOTICE) | Icelandic | — | 2 / 2 | [LPPL-1.3c](is/LICENSE) |
| [it](it/NOTICE) | Italian | 4.9 2014/04/22 | 2 / 2 | [MIT](it/LICENSE) |
| [ka](ka/NOTICE) | Georgian | 0.3 (April 2013) | 1 / 2 | [MIT](ka/LICENSE) |
| [kk](kk/NOTICE) | Kazakh | 0.1 Date 7 june 2025 | 2 / 2 | [public domain](kk/LICENSE) |
| [kmr](kmr/NOTICE) | Kurmanji, Northern Kurdish | 1.0 | 2 / 2 | [LPPL-1.3c](kmr/LICENSE) |
| [la](la/NOTICE) | Latin | 3.201 2016-08-28 | 2 / 2 | [MIT](la/LICENSE) |
| [lt](lt/NOTICE) | Lithuanian | — | 2 / 2 | [MIT](lt/LICENSE) |
| [lv](lv/NOTICE) | Latvian | 0.3, 2005-09-14 | 2 / 2 | [LGPL-2.1-only](lv/LICENSE) |
| [mk](mk/NOTICE) | Macedonian | 0.1 | 2 / 2 | [GPL-2.0-or-later](mk/LICENSE) |
| [mn-cyrl](mn-cyrl/NOTICE) | Mongolian, Cyrillic script | v1.2 2008/03/23 | 2 / 2 | [MIT](mn-cyrl/LICENSE) |
| [mul-ethi](mul-ethi/NOTICE) | Multiple languages using the Ethiopic script | 0.2 2016-05-22 | 1 / 1 | [MIT](mul-ethi/LICENSE) |
| [nb](nb/NOTICE) | Norwegian Bokmål, bokmål, norsk bokmål | 2007-02-10 | 2 / 2 | [the file's own permission](nb/LICENSE) |
| [nl](nl/NOTICE) | Dutch | 1.1 (November 1996) | 2 / 2 | [MIT](nl/LICENSE) |
| [nn](nn/NOTICE) | Norwegian Nynorsk, nynorsk | 2007-02-10 | 2 / 2 | [the file's own permission](nn/LICENSE) |
| [oc](oc/NOTICE) | Occitan | 0.1 2016/02/04 | 2 / 2 | [MIT](oc/LICENSE) |
| [pi](pi/NOTICE) | Pāli | 2018-06-29 | 1 / 2 | [MIT](pi/LICENSE) |
| [pl](pl/NOTICE) | Polish | 3.0a, Wednesday, May 17th, 1995 | 2 / 2 | [MIT](pl/LICENSE) |
| [pms](pms/NOTICE) | Piedmontese | 1.0 2013/02/14 | 2 / 2 | [MIT](pms/LICENSE) |
| [pt](pt/NOTICE) | Portuguese | 1.4 2024-07-13 | 2 / 3 | [BSD-3-Clause](pt/LICENSE) |
| [rm](rm/NOTICE) | Romansh | 2.0 2024-10-29 | 2 / 2 | [MIT](rm/LICENSE) |
| [ru](ru/NOTICE) | Russian | 2003/03/10 | 2 / 2 | [LPPL-1.3c](ru/LICENSE) |
| [sh-cyrl](sh-cyrl/NOTICE) | Serbocroatian, Cyrillic script | 2.02 Jun 22, 2008 | 2 / 2 | [LPPL-1.3c](sh-cyrl/LICENSE) |
| [sh-latn](sh-latn/NOTICE) | Serbocroatian, Latin script | 2.02 22 June 2008 | 2 / 2 | [LPPL-1.3c](sh-latn/LICENSE) |
| [sk](sk/NOTICE) | Slovak | 2.0 1992-04-24 | 2 / 3 | [MIT](sk/LICENSE) |
| [sl](sl/NOTICE) | Slovenian | 2.3 | 2 / 2 | [MIT](sl/LICENSE) |
| [sq](sq/NOTICE) | Albanian | 2025-01-10 | 2 / 2 | [MIT](sq/LICENSE) |
| [sr-cyrl](sr-cyrl/NOTICE) | Serbian, Cyrillic script | 1.0a 2003-06-09 | 2 / 2 | [GPL-2.0-or-later](sr-cyrl/LICENSE) |
| [sv](sv/NOTICE) | Swedish | 1994-03-03 | 2 / 2 | [LPPL-1.3c](sv/LICENSE) |
| [tk](tk/NOTICE) | Turkmen | 0.1 16 March 2010 | 2 / 2 | [MIT](tk/LICENSE) |
| [tr](tr/NOTICE) | Turkish | — | 2 / 2 | [LPPL-1.3c](tr/LICENSE) |
| [uk](uk/NOTICE) | Ukrainian | 2001/05/10 | 2 / 2 | [MIT](uk/LICENSE) |
| [zh-latn-pinyin](zh-latn-pinyin/NOTICE) | Mandarin Chinese, pinyin transliteration | 2018-11-25 | 1 / 2 | [MIT](zh-latn-pinyin/LICENSE) |

Not packed, each with its reason in `manifest.json`:

- **Deferred**, patterns over letters of more than one code point (combining marks, zero-width
  joiners): `as`, `bn`, `cop`, `cu`, `gu`, `hi`, `kn`, `la-x-classic`, `la-x-liturgic`, `ml`, `mr`, `or`, `pa`, `sa`, `ta`, `te`, `th`.
- **Excluded**: `ro` (no permission to redistribute stated anywhere the collection keeps); `ar`,
  `fa`, `he`, `vi` (hyph-utf8 has no patterns for them); `no` and `mn-cyrl-x-lmc` (no patterns
  of their own: they load `nb` and `mn-cyrl`).

The licence choice, alphabets (apostrophes, the hyphen-minus) and case maps are decided in
[the provider contract](../../docs/TEXT_COMPOSITION.md#alphabets). The `.tex` files are never
parsed by the runtime or generator; the plain files are generator inputs.

`manifest.json` records source paths/hashes, commit, alphabet, explicit one-scalar case map,
minima, licence, compiler version, table counts and each pack's file, size and SHA-256. Files
under `upstream/` are exact copies. `packs/<tag>.hyph` is separate, deterministic Litryn output in
the [pack format](../../docs/TEXT_COMPOSITION.md#pack-format); never hand-edit it. The engine
holds no patterns: the host supplies each pack the first time text in its language hyphenates
(natively from this directory, in the browser as a served file), and builds use no Python or TeX.
`packs/<script>.words` beside them are the word lists of dictionary line breaking, compiled from
`../line-dictionaries` by `tools/compile_line_dictionary.py` ([format](../../docs/TEXT_COMPOSITION.md#dictionary-line-breaking), [pins](../../docs/TYPESETTING.md#line-breaking-word-lists)).

Explicit offline maintenance:

```sh
python3 tools/compile_hyphenation.py          # regenerate and update derived hashes
python3 tools/compile_hyphenation.py --check  # regenerate in memory and compare
python3 tools/test_compile_hyphenation.py    # malformed input/table/drift controls
```

`--audit` verifies source and pack hashes without regeneration and is part of
`tools/validate.py modules`. The focused `hyphenation_liang` profile also runs
`--check`, negative controls, real-provider tests and optimizer integration.
No CMake configure/build step invokes the compiler.

Updates require a fresh per-language metadata/licence/minima/case-map review,
explicit upstream commit and hashes, deterministic regeneration, source-pattern
oracle comparison and native/Wasm validation. Do not track latest upstream data.
See [the provider contract](../../docs/TEXT_COMPOSITION.md#liang-patterns).
