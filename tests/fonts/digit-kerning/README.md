# Digit kerning fixtures

Both fonts are Tinos Regular (`dependencies/fonts/tinos`, SIL OFL 1.1; OFL.txt keeps its copyright
and licence) modified by `make_font.py`: cut to Basic Latin, renamed, its hinting and layout tables
left out. They witness TEXT_COMPOSITION "Generated numbers": a number the document gives looks as
the same one typed there does.

- `DigitKerning-Regular.ttf`, Litryn Digit Kerning, is given only the features that `make_font.py`
  lists. All its digits have one width, and some are set otherwise beside some characters: a 7 after
  an f and a 4 before a full stop stand closer to it, a 5 closer to a 3 before it, a 1 closer to a
  hyphen with a 1 behind it, a 9 between two x has them capitals, and at the right edge of a line a 6
  hangs. It has superiors of 1, 2 and 3 alone.
- `DigitsToFour-Regular.ttf`, Litryn Digits To Four, has no digit above 4, so that a number's digits
  come from two families of a list.

manifest.json records each file's SHA-256 hash, which `tools/validate.py modules` checks, and the
fontTools version that wrote the fonts; that version writes the same bytes again. Builds never
download fonts.
