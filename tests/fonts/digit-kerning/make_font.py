"""Writes the digit kerning fixtures of TEXT_COMPOSITION "Generated numbers": Tinos Regular
(dependencies/fonts/tinos, SIL OFL 1.1) cut to Basic Latin, its hinting and its own layout tables
left out. DigitKerning-Regular.ttf, renamed Litryn Digit Kerning, is given only the features below,
by which some of its digits, all of one width, are set otherwise beside some characters.
DigitsToFour-Regular.ttf, renamed Litryn Digits To Four, has no feature and no digit above 4. Run
from the repository root with a fontTools 4.x: python3 -I tests/fonts/digit-kerning/make_font.py,
then refresh manifest.json's digests. The output is the same bytes for the same fontTools version
(manifest.json names the one that wrote it)."""

import sys
from pathlib import Path

from fontTools import subset
from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.ttLib import TTFont

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parents[2] / "dependencies/fonts/tinos/Tinos-Regular.ttf"

# A 7 comes closer to an f before it and a 4 to a full stop after it, as in Caladea; 3 and 5 come
# closer to each other in that order alone, and a 1 to a hyphen with a 1 behind it. A 9 with an x on
# both its sides has them capitals, which neither side alone shows. It has superiors of 1, 2 and 3
# alone. The last is a line's edge: at the right one a 6 hangs, no other digit.
FEATURES = """
languagesystem DFLT dflt;
languagesystem latn dflt;

feature kern {
    pos f seven -170;
    pos four period -150;
    pos three five -90;
    pos one' -180 hyphen one;
} kern;

lookup capital {
    sub x by X;
} capital;

feature calt {
    sub x' lookup capital nine' x' lookup capital;
} calt;

feature sups {
    sub one by I;
    sub two by Z;
    sub three by E;
} sups;

feature lfbd {
    pos T <-150 0 -150 0>;
} lfbd;

feature rtbd {
    pos T <0 0 -100 0>;
    pos six <0 0 -120 0>;
} rtbd;
"""

BASIC_LATIN = range(0x20, 0x7F)


def write(family: str, file: str, unicodes: list[int], features: str) -> None:
    font = TTFont(SOURCE, recalcTimestamp=False)
    options = subset.Options()
    options.layout_features = []
    options.hinting = False
    options.drop_tables += ["GSUB", "GPOS", "GDEF", "kern", "DSIG", "hdmx", "LTSH", "VDMX", "Debg"]
    options.name_IDs = [0, 1, 2, 3, 4, 5, 6]
    sub = subset.Subsetter(options)
    sub.populate(unicodes=unicodes)
    sub.subset(font)
    names = font["name"]
    for record in list(names.names):
        if record.nameID in (1, 3, 4, 6):
            value = {
                1: family,
                3: family + " Regular; generated",
                4: family + " Regular",
                6: family.replace(" ", "") + "-Regular",
            }[record.nameID]
            names.setName(value, record.nameID, record.platformID, record.platEncID, record.langID)
    if features:
        addOpenTypeFeaturesFromString(font, features, tables=["GSUB", "GPOS"])
    font["head"].modified = font["head"].created
    font.save(HERE / file, reorderTables=True)


def main() -> int:
    write("Litryn Digit Kerning", "DigitKerning-Regular.ttf", [*BASIC_LATIN], FEATURES)
    to_four = [u for u in BASIC_LATIN if not ord("5") <= u <= ord("9")]
    write("Litryn Digits To Four", "DigitsToFour-Regular.ttf", to_four, "")
    return 0


if __name__ == "__main__":
    sys.exit(main())
