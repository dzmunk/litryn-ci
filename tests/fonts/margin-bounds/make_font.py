"""Writes MarginBounds-Regular.ttf, the optical margin fixture of TEXT_COMPOSITION "Optical margin
alignment": Tinos Regular (dependencies/fonts/tinos, SIL OFL 1.1) cut to Basic Latin, the quotes
and dashes and the Hebrew letters, renamed Litryn Margin Bounds, its hinting and its own layout
tables left out, and given only the OpenType `lfbd` and `rtbd` features below, single adjustments
in the design units of its 2048 per em. Run from the repository root with a fontTools 4.x:
python3 -I tests/fonts/margin-bounds/make_font.py, then refresh manifest.json's digests. The output
is the same bytes for the same fontTools version (manifest.json names the one that wrote it)."""

import sys
from pathlib import Path

from fontTools import subset
from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[2] / "dependencies/fonts/tinos/Tinos-Regular.ttf"
FAMILY = "Litryn Margin Bounds"

# `lfbd` moves a glyph at a line's left edge left by its placement and narrows its advance alike;
# `rtbd` narrows the advance of one at the right edge, so it stands out past the margin. J's left
# bound moves it inward: listed, it hangs nothing there. V, the parentheses and the Hebrew letters
# but alef and shin are listed by neither; comma has a right bound alone.
FEATURES = """
languagesystem DFLT dflt;
languagesystem latn dflt;
languagesystem hebr dflt;

feature lfbd {
    pos T <-150 0 -150 0>;
    pos A <-100 0 -100 0>;
    pos J <40 0 40 0>;
    pos period <-60 0 -60 0>;
    pos hyphen <-250 0 -250 0>;
    pos quotedblleft <-400 0 -400 0>;
    pos alef <-120 0 -120 0>;
    pos shin <-90 0 -90 0>;
} lfbd;

feature rtbd {
    pos T <0 0 -100 0>;
    pos period <0 0 -300 0>;
    pos comma <0 0 -280 0>;
    pos hyphen <0 0 -250 0>;
    pos quotedblright <0 0 -350 0>;
    pos alef <0 0 -110 0>;
    pos shin <0 0 -80 0>;
} rtbd;
"""

UNICODES = [*range(0x20, 0x7F), 0xA0, 0xAD, 0x2010, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D]
UNICODES += list(range(0x05D0, 0x05EB))


def main() -> int:
    font = TTFont(SOURCE, recalcTimestamp=False)
    options = subset.Options()
    options.layout_features = []
    options.hinting = False
    options.drop_tables += ["GSUB", "GPOS", "GDEF", "kern", "DSIG", "hdmx", "LTSH", "VDMX", "Debg"]
    options.name_IDs = [0, 1, 2, 3, 4, 5, 6]
    sub = subset.Subsetter(options)
    sub.populate(unicodes=UNICODES)
    sub.subset(font)
    names = font["name"]
    for record in list(names.names):
        if record.nameID in (1, 3, 4, 6):
            value = {
                1: FAMILY,
                3: FAMILY + " Regular; generated",
                4: FAMILY + " Regular",
                6: FAMILY.replace(" ", "") + "-Regular",
            }[record.nameID]
            names.setName(value, record.nameID, record.platformID, record.platEncID, record.langID)
    addOpenTypeFeaturesFromString(font, FEATURES, tables=["GPOS"])
    font["head"].modified = font["head"].created
    font.save(HERE / "MarginBounds-Regular.ttf", reorderTables=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
