# Digit context fixture

`DigitContext-Regular.ttf` is Tinos Regular (`dependencies/fonts/tinos`, SIL OFL 1.1; OFL.txt keeps
its copyright and licence) modified by `make_font.py`: cut to the digits, x, X, y, Y and the space,
renamed Litryn Digit Context, its hinting and layout tables left out, and given only the `calt`
substitutions that `make_font.py` lists, whose context is a digit: x after one becomes X, y before
one becomes Y. It witnesses TYPESETTING "A run's context": shaped in one buffer the substitutions
fire; with the digit in another run, given to the shaper as context, they do not.
manifest.json records each file's SHA-256 hash, which `tools/validate.py modules` checks, and the
fontTools version that wrote the font; that version writes the same bytes again. Builds never
download fonts.
