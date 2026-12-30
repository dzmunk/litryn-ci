# Optical margin fixture

`MarginBounds-Regular.ttf` is Tinos Regular (`dependencies/fonts/tinos`, SIL OFL 1.1; OFL.txt keeps
its copyright and licence) modified by `make_font.py`: cut to Basic Latin, the quotes, dashes and
Hebrew letters, renamed Litryn Margin Bounds, its hinting and layout tables left out, and given only
the OpenType `lfbd` and `rtbd` features that `make_font.py` lists. It is the face's own optical
margin data of TEXT_COMPOSITION "Optical margin alignment": which glyphs it lists on each side, the
amounts it sets them by, a glyph it moves inward (J's left) and glyphs it lists on neither side.
manifest.json records each file's SHA-256 hash, which `tools/validate.py modules` checks, and the
fontTools version that wrote the font; that version writes the same bytes again. Builds never
download fonts.
