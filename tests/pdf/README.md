# Placed-PDF fixtures

Inputs to `litryn_pdf_tests` (`tests/test_pdf.c`), embedded at configure time
(`cmake/Tests.cmake`) so native and Wasm runs read the same bytes. Each is an original Litryn
test page under the repository license, no external artwork or font: a proof sheet (a light
ground, a red triangle in the top-left corner and a blue bar along the bottom, so a rotation or
mirroring shows), the word LITRYN in a Type 3 font of block letters drawn by its own glyph
procedures, and an 8×6 RGB ramp as an image XObject.

`make_fixtures.py` writes every byte of them, and of the example's
`examples/resources/leaflet.pdf` and `leaflet-cover.pdf`: the PDF syntax, the cross-reference
sections and the Flate streams, by its own deterministic DEFLATE encoder (stored, fixed and
dynamic Huffman blocks, greedy LZ77), so they are the same with any Python and any zlib. Run it
from the repository root; the committed files are its output.

- `classic.pdf`: PDF 1.4, a classic cross-reference table, one 200 by 100 point page; its
  contents a dynamic Huffman stream.
- `rotated.pdf`: the same page with `/Rotate 90` inherited from the page tree.
- `cropped.pdf`: a 300 by 200 media box inherited from the page tree, a crop box written with its
  corners reversed, and bleed, trim and art boxes, the bleed box outside the crop box.
- `object-streams.pdf`: PDF 1.5, two pages (200 by 100 and 150 by 250), the catalog, page tree,
  pages and font in an object stream, a cross-reference stream with the PNG Up predictor, and the
  second page's contents with an indirect `/Length`.
- `contents-array.pdf`: contents as two streams, a Flate one opening `q` and an unfiltered one
  closing `Q`.
- `incremental.pdf`: an original and an update appended with `/Prev` replacing the page's
  contents.

Refused and damaged inputs are built by the test from these bytes or written there.
`tests/test_pdf_inflate.c` holds the in-tree inflater to the pinned zlib on streams zlib writes.
