# Tinos painting fixtures

Unmodified static TrueType instances from [googlefonts/tinos](https://github.com/googlefonts/tinos)
at `3b4482a99b80ea5fc75f187b1be3120a3f5905b3`, under SIL OFL 1.1. The original copyright
and license are in OFL.txt. manifest.json records upstream paths and SHA-256 hashes.
These are explicit test/demo resources, not a language default or system-font fallback.

The existing HarfBuzz tree has individual/subset fonts but no audited matching four-style
fixture set for the preview. This set retains real regular, bold, italic and bold-italic
instances, Latin/Greek/Cyrillic/Hebrew coverage and OpenType shaping tables. Its fi feature is discretionary, not a default liga assertion; the separate
Source Serif fixture proves default mixed-origin fi shaping. Tests verify exact
style/combining behavior rather than assuming names imply font identity. Configure/build never fetch these files.
