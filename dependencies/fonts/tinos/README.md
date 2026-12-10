# Tinos, the release's default family

Unmodified static TrueType instances from [googlefonts/tinos](https://github.com/googlefonts/tinos)
at `3b4482a99b80ea5fc75f187b1be3120a3f5905b3`, under SIL OFL 1.1. The original copyright
and license are in OFL.txt. manifest.json records upstream paths and SHA-256 hashes, which
`tools/validate.py modules` checks.

These four faces (regular, bold, italic and bold italic) set every document that declares no
`\font` (LANGUAGE §7): `litryn compile` reads them from here unless `--font-dir` names another
directory, and the editor host, the browser app and the SDK host use the same files. They hold
Latin, Greek, Cyrillic and Hebrew and OpenType shaping tables; their fi feature is discretionary,
not a default ligature. A release pins their bytes (`cli/compatibility.c`). Builds never download
fonts, and system fonts are never discovered.
