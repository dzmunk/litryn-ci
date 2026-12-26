# Example image

`gradient.png` is an original Litryn 8×6 RGBA test pattern under the repository
license. Pixels are `(30*x, 40*y, 90, 255)`. It contains only IHDR, a stored-DEFLATE
IDAT, and IEND; no external assets, metadata or orientation instructions.

SHA-256: `27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019`.
The independent native PNG fixture retains literal bytes and digest expectations.

`river.png` is an original Litryn 640×400 RGB illustration under the repository
license: contour fields, a river and three stopping places. It uses no external
artwork. The Field Notes gallery entry packages these immutable bytes.

SHA-256: `29a7018abc5f0e74408871edfd56a50325dddab82f8aea8471f01075f64a87f7`.

`river-brighter.png` is `river.png` with brightness 15% and contrast 130% captured into new
samples (each sRGB channel value c in 0 to 1 becomes 1.3 (c - 1/2) + 1/2 + 0.15, clamped, rounded
ties-even), as a photo adjustment is a new image. The composition example places it beside the
original.

SHA-256: `390577da39c11f9e84b11beaf515035567a534eddbe767ec9d61294887a58ed4`.

`fade.png` is an original Litryn 64×32 RGBA alpha ramp under the repository license: black, with
alpha rising from 0 at the left edge to 255 at the right. The composition example uses it as a
mask input. It contains only IHDR, a DEFLATE IDAT, and IEND.

SHA-256: `049efaf9767e0b24a259fbb311bcadfd6b807e2bf1575a8224854e133915a786`.

`star.png` is an original Litryn 160×160 RGBA image under the repository license: an orange
five-pointed star (outer radius 76, inner 32 pixels, centred) on a transparent ground, each pixel's
alpha the share of its 4×4 samples inside the star, rounded half up. The Shadows and glows example
casts a shadow from its alpha. It contains only IHDR, a DEFLATE IDAT, and IEND.

SHA-256: `d59d01cd4708119e2e9b75bf93166c05442b5d86c378d1b06dc776949a35e5fa`.

`harbour.jpg` is an original Litryn 480×300 illustration under the repository license: a dusk sky,
a sun, a sea of banded waves and a sailing boat, drawn from fixed shapes and formulas with no
external artwork. It is a baseline JPEG (YCbCr 4:2:0, quality 82, JFIF density 120 per inch)
written by Pillow 12.3 (libjpeg-turbo). `harbour-grey.jpg` is the same picture in grey, a
progressive JPEG, and `harbour-cmyk.jpg` in CMYK with Adobe's inverted samples, both at 240 per
inch. `harbour.jpg` carries an sRGB ICC profile (APP2 `ICC_PROFILE`, the 588-byte profile
LittleCMS 2 builds as "sRGB built-in", inserted after the JFIF segment), as cameras and phones
write one; the others none. No EXIF or orientation. The JPEG example places all three.

SHA-256: `b50ba3afbf995626f1e2ed2a0cf78d6933eb50adaab944cec8779da0954d3111` (`harbour.jpg`),
`c3fd4559ed8c218de3f23ce33ecef0d2f1c67853926c8eeafca65817a76aa298` (`harbour-grey.jpg`),
`cb61b0912cdf52eba8ceeca1c7e2e3dd263027f328d195ff3db7ededd938e71a` (`harbour-cmyk.jpg`).

`harbour-turned.jpg` is `harbour.jpg`'s picture turned a quarter anticlockwise and stored 300 by 480,
with an Exif APP1 stating orientation 6 (turn it a quarter clockwise to show it) and an EXIF
resolution of 240 per inch (`XResolution`, `YResolution`, `ResolutionUnit` 2), its JFIF density
stating no unit: as a phone stores a photo taken on its side. `harbour-wide.jpg` is the picture's
sRGB samples taken through linear light to Adobe RGB (1998)'s primaries and white (D65) and its
transfer, gamma 563/256, with a matrix/TRC display profile of those colorants (adapted to D50)
built by hand, 552 bytes, embedded in APP2; LittleCMS takes it back to sRGB within 1.8 of the
original on average. Both are baseline 4:2:0 at quality 82, written by Pillow 12.3, and placed by
the JPEG example.

SHA-256: `8664c1f3db6a97a8a562270b0ec5b4780743f2fee165e68970d8e319fdb8fa0a` (`harbour-turned.jpg`),
`664f878353665889d4ed811d6b20dc53b3355b05b293732dc8a773622f305ef6` (`harbour-wide.jpg`).

`river-linear.png` is `river.png` resized to 320 by 200 (Lanczos) with each sRGB sample decoded to
linear light and stored at 8 bits, rounded, stated by a `gAMA` of 100000 (1.0) and a `pHYs` of 160
per inch; IHDR, gAMA, pHYs, one IDAT and IEND. The PNG forms example places it.

SHA-256: `7db91a391f5850ace71a11a8c036feb96600acff1e76be2026e0b47f63d677be`.

`harbour.tif`, `harbour-cmyk16.tif` and `star.tif` are TIFFs of those pictures written by
ImageMagick 7.1.2 with no metadata (`-strip`): `harbour.tif` is `harbour.jpg`'s pixels, RGB at 8
bits, LZW with a horizontal predictor in strips of 16 rows, at 240 per inch; `harbour-cmyk16.tif`
is that picture resized to 320 by 200 and converted to CMYK at 16 bits a sample, ZIP (Deflate)
with a predictor, at 160 per inch; `star.tif` is `star.png`'s pixels with unassociated alpha, ZIP
with a predictor, at 160 per inch. The TIFF images example places them.

SHA-256: `4d353f01fbd8770dcf9c02834a39f85bb6ffa0bfae92c58f29124bc0e025ee1e` (`harbour.tif`),
`31ea6bf335dfcde97dd9ba5eb4fd8420feb3fc1ba2d3d701a1d2d7beac2e2e87` (`harbour-cmyk16.tif`),
`bcf2c8a95a7353d42a689bfec3c184497d337721ce00664acd44a5ffb070ad77` (`star.tif`).

`leaflet.pdf` is an original Litryn two-page PDF under the repository license, a 288 by 180 point
proof sheet on each page (a light ground, a red triangle in the top-left corner, a blue bar along
the bottom, the word LITRYN in a Type 3 font of block letters drawn by its own glyph procedures, an
8×6 RGB ramp as an image; the back page adds a green block), its catalog, page tree, pages and font
in an object stream with a cross-reference stream. `leaflet-cover.pdf` is the same sheet as a
classic one-page PDF turned a quarter by `/Rotate 270`, with a crop box 12 points inside its media
box. Both are written byte for byte, with no external artwork, font or library, by
`tests/pdf/make_fixtures.py` (tests/pdf/README.md). The placed PDF pages example places them.

SHA-256: `98feb084fc7091c2a2f06336e609988d85851c5b2489d7e106dc95c8469f9c00` (`leaflet.pdf`),
`89a11b39f70810219c92e822a7a1d8a0d615683aeeb25b3fb7c914fd8d0fd0ce` (`leaflet-cover.pdf`).

`compass.svg` is an original Litryn drawing under the repository license, written by hand: a
compass rose of circles, needles turned by transforms, a radial and a linear gradient, a sea clipped
to the inner circle at 35% opacity and a dashed ring, in a 200-unit viewBox at 2 by 2 inches; its
four small gold points are one path drawn again, turned, by three `use` elements. It uses no
text, image, filter or reference outside itself. The placed SVG example places it.

`chart-label.svg` is an original Litryn drawing under the repository license, written by hand: a
2 by 0.5 inch cartouche, a rounded frame and two lines of text centred by `text-anchor`, "North
Cape" at 17 units, underlined by `text-decoration`, and an italic "bearing true north" at 10,
underlined by a wave (`text-decoration: underline wavy` in its `style`), in `'Tinos', serif`. The placed SVG
example places it under the large rose and declares Tinos's regular and italic faces, which set its
words.

SHA-256: `aa4f79e6c2f7b8ea7a2dec75264ae3fa8888ebeffb7348bd112ec1f015b7fbf5`.

`tide-sign.svg` is an original Litryn drawing under the repository license, written by hand: a
1.5 by 0.75 inch tide board, a rounded frame and three lines of text centred by `text-anchor` in
`'Tinos', serif`; its port's name, "Kirkwall", is written once in its `defs` and set twice by
`tref` (one `xlink:href`, one plain `href`), at 18 units and in italic at 9; the time between
them is spaced by a 0.6 unit `letter-spacing`, keeps two spaces by `xml:space="preserve"` and
is underlined in rust by the `text-decoration` of a `g` around it, whose fill is rust; its
face is filled by a `radialGradient` in its box's units, an ellipse on the wide box. The placed SVG
example places it beside the cartouche.

SHA-256: `6866a79413c9edaf05fbc88dcec993f50d7ba3aa53916cc0c29699b6e6c4bca3`.

`harbour-banner.svg` is an original Litryn drawing under the repository license, written by hand:
a 1.5 by 0.75 inch banner, a rounded frame and three lines of text in `'Tinos', serif` whose
characters take their own places: "HARBOUR" at 19 units, white and outlined by a 0.8 unit
stroke, from a list of seven `x` values, each letter turned by a `rotate` list; "swell from the west" at 11, centred, rising and falling by a
`dy` list; and "Pilot on station at dawn" at 9, centred as one chunk, its italic words a `tspan`
with no `x` or `y` that goes on from the run before. The placed SVG example places it 1in wide
beside the small rose.

`harbour-arch.svg` is an original Litryn drawing under the repository license, written by hand:
a 2.25 by 0.75 inch arch whose words follow paths: "SAFE HAVEN" at 7 units in `'Tinos', serif`,
spread to 90 units by `textLength` and filled with a `linearGradient` from sea blue to sand across
its box; "PORT OF KIRKWALL" at 15 units along a quadratic arch by a `textPath`, letter-spaced 1.5
units, centred at half its length (`startOffset="50%"`, `text-anchor="middle"`), and the italic
motto "a harbour of refuge" at 8 bent along a dashed rope drawn by a `use` (`method="stretch"`),
overlined by `text-decoration`, its line bent with it. The placed SVG example places it at its
natural size above the small rose.

SHA-256: `6597ecac0ba1efed004f0ea96caa557af27efbdd1f0e92ee771b8d0f7ba14546`.

SHA-256: `d3791eb69e15b71089576cb9d64ffc11fb52c8541fddac854674acb92ef9b8f8`.

`route-map.svg` is an original Litryn drawing under the repository license, written by hand: a
walking route in black line work, a coast in a 3-unit stroke, a dashed path, two stops, a block and a
north arrow in exactly `#000`, and a scale bar in `#222`, in a 300 by 200 viewBox at 3 by 2 inches.
The print-ready example places it: with a CMYK profile its `#000` prints as K100.

SHA-256: `3a3807acd637796e62c82e674852d1625e23078bd5e8fde44c8167bf341083a1`.

`litryn-cmyk.icc` is a CMYK output profile (ICC v2.4, class `prtr`, PCS Lab) for an ideal press,
written byte for byte by `tools/icc_profiles.py`, which documents its ink model; `tools/validate.py
modules` checks that it is the generator's output. Its copyright names the Litryn project. It is for
the examples and tests: a print shop's own profile replaces it. The print-ready example names it.

SHA-256: `184a72e1ef1696ce13e47d63e466e564e0035c14448a13d14ad8e6449f9cd563`.

An image's file lies inside its project, so `editorial-publication/images/` and
`starters/images/` hold exact copies of `river.png` and, for the editorial publication,
`gradient.png`, with the same digests.

The other pictures in `starters/images/` are original Litryn vector drawings under the repository
license, drawn for the starters from rectangles, circles and paths, with no text and no external
artwork: `bar-chart.svg` (bars on a baseline, for the modern report), `leaves.svg` (a sprig of
leaves, for the classic flyer, newsletter and brochure), `mountains.svg` (layered ridges under a
sun, for the exhibition poster and the magazine feature) and `waves.svg` (layered swells, for the
social post). SHA-256: `bar-chart.svg`
`0790fb19782579772bb4d727fcc9a424f6ec901d957e96a2741a4383036a600b`, `leaves.svg`
`97396280d9560492c2ec6cb557d7167c9439d5a6e5f13dbec0ae0564de2d12f7`, `mountains.svg`
`d9f1c2f4764152a3dc12f2aed75f9ad26e8ccb57f49e9e20cafb0d396335de6c`, `waves.svg`
`8494953d0da0c16285a23bcaed8db53ae6755eea1492af45ac2779eebd0f5b56`.

`SourceSerifVariable-Roman.ttf` is Adobe's Source Serif Variable roman, a variable TrueType face
(glyf and gvar, with avar, HVAR and MVAR) with one axis, `wght`, from 200 to 900 (default 389.34).
It is the unmodified subsetting fixture of the vendored HarfBuzz 14.5.0 (upstream commit
`863d3f7787c6df18d20e4535c5906bf3eb803bd5`, TYPESETTING), at
`dependencies/harfbuzz/test/subset/data/fonts/SourceSerifVariable-Roman.ttf`. Its name table
gives the copyright “© 2014 - 2017 Adobe Systems Incorporated (http://www.adobe.com/), with
Reserved Font Name ‘Source’” and the SIL Open Font License 1.1; `SourceSerifVariable-OFL.txt`
holds that notice and the licence's text. The Variable fonts example declares it once, without a weight, so it
provides every whole weight from 200 to 900.

SHA-256: `dc2e1afa4f67546bbd9bc2f6515a00c000042a4b8d99f825a0fcad656ed83170`.

`Tinos-Pair.ttc` is a font collection (`ttcf`, version 1) of two faces: index 0 is Tinos Regular
and index 1 Tinos Bold, the unmodified files of `dependencies/fonts/tinos` (googlefonts/tinos at
`3b4482a99b80ea5fc75f187b1be3120a3f5905b3`) placed one after the other at four-byte boundaries,
each table's offset moved to where its face now lies and no other byte changed;
`tests/compile_refusals.mjs` builds the same bytes from those files. Tinos is under the SIL Open
Font License 1.1; `Tinos-OFL.txt` holds its copyright notice and the licence's text. The Font
collection example declares each face by its index.

SHA-256: `dc6779c0906baa68f07cb24f23488dfc636ff2da69d5100f88fe5d9eb4968ac6`.

`MarginBounds-Regular.ttf` is a demonstration font, Litryn Margin Bounds: Tinos Regular
(`dependencies/fonts/tinos`) cut to Basic Latin, the quotation marks, dashes and Hebrew letters,
without hinting or layout tables, and given only OpenType `lfbd` and `rtbd` features with exaggerated
amounts. It is the bytes `tests/fonts/margin-bounds/make_font.py` writes, the test font of optical
margin alignment by a face's own data. Tinos is under the SIL Open Font License 1.1;
`Tinos-OFL.txt` holds its copyright notice and the licence's text. The Font margins example sets a
paragraph in it beside one in Tinos.

SHA-256: `2edbcb92470e0b75e9123413cc7e2d9c06d4231f6599524324a988b6be3f3738`.
