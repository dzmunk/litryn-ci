"""Writes DigitContext-Regular.ttf, the digit context fixture of TYPESETTING "Shaping a run":
Tinos Regular (dependencies/fonts/tinos, SIL OFL 1.1) cut to the digits, x, X, y, Y and the space,
renamed Litryn Digit Context, its hinting and its own layout tables left out, and given only the
`calt` lookups below, whose context is a digit: x after a digit becomes X, y before one becomes Y.
Run from the repository root with a fontTools 4.x: python3 -I
tests/fonts/digit-context/make_font.py, then refresh manifest.json's digests. The output is the
same bytes for the same fontTools version (manifest.json names the one that wrote it)."""

import sys
from pathlib import Path

from fontTools import subset
from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[2] / "dependencies/fonts/tinos/Tinos-Regular.ttf"
FAMILY = "Litryn Digit Context"

# Contextual substitutions whose backtrack and lookahead are digits: within one buffer they fire;
# a digit in another run, which a run's shaping reads only as context, never fires them.
FEATURES = """
languagesystem DFLT dflt;
languagesystem latn dflt;

@digits = [zero one two three four five six seven eight nine];

feature calt {
    sub @digits x' by X;
    sub y' @digits by Y;
} calt;
"""

UNICODES = [0x20, *range(0x30, 0x3A), 0x58, 0x59, 0x78, 0x79]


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
    addOpenTypeFeaturesFromString(font, FEATURES, tables=["GSUB"])
    font["head"].modified = font["head"].created
    font.save(HERE / "DigitContext-Regular.ttf", reorderTables=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
