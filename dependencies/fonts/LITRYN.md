# The release's font catalogue

The release's default family, [Tinos](tinos/README.md), which sets a document declaring no `\font`,
and its maths face, [STIX Two Math](stix-two-math/README.md), live here beside the catalogue,
each with its own manifest; they are not catalogue families.

Unmodified font files of the families a document uses by name alone (LANGUAGE "Font catalogue"),
one directory a family, each with its licence. [catalogue.json](catalogue.json) lists every family
in catalogue order (the order their faces join a document's), its kind, its version (the faces'
OpenType version string) and licence, and every face: its file, where it came from, its weight when
static (a variable face covers its axis) and whether it is italic, its size and SHA-256.

Sources:

- Source Serif 4, EB Garamond, Crimson Pro, Literata, Source Sans 3, Inter, IBM Plex Sans, JetBrains
  Mono and IBM Plex Mono: `google/fonts` at commit `4662aa00aa3cbe69de11428b65ead922c2ab9683`, each
  family's `ofl/` directory (variable faces renamed without their axis brackets).
- Libertinus Serif and Libertinus Math: the upstream release archive `Libertinus-7.051.zip`
  (`static/OTF`), digest in `catalogue.json`.
- Fira Math: the upstream release `v0.3.4`, `FiraMath-Regular.otf`, its `LICENSE` kept as `OFL.txt`.
- Latin Modern Math: CTAN's `lm-math.zip` (version 1.959), digest in `catalogue.json`, with its GUST
  Font License (LPPL 1.3c) and README.

Every family is redistributable with its licence: the SIL Open Font License 1.1, and the GUST Font
License for Latin Modern Math. No face sets OS/2 `fsType` to restricted embedding, which
`tools/font_catalogue.py` checks with each file's bytes, size and digest, the files present in each
directory, each static face's weight and that each maths family's faces hold a MATH table. It writes
the table the hosts compile in (`cli/font_catalogue_faces.h`); `tools/validate.py modules` runs it
with `--check`. The browser app serves each face as `catalogue-FILE` and appends each licence to its
`LICENSES.txt`.
