# Placed-SVG fixtures

Inputs to `litryn_svg_tests` (`tests/test_svg.c`), embedded at configure time
(`cmake/Tests.cmake`) so native and Wasm runs read the same bytes. Each is an original Litryn
drawing under the repository license, written by hand for these tests, with no external artwork,
font or reference; asymmetric marks (a red corner, a lone circle) show any turn or mirroring.

- `shapes.svg`: every shape (`rect` rounded and square, `circle`, `ellipse`, `line`, `polyline`,
  `polygon`, `path`), every path command with relative and absolute forms and two arcs, a
  transform list with a rotation about a point and a skew, group and fill opacity, caps, joins, a
  miter limit, dashes, the even-odd rule, named, `#rgb` and `rgb()` colours, `currentColor` and the
  `style` attribute; 120 by 80 mm.
- `gradients.svg`: a linear gradient across its box, one in user space by a reference to it with a
  `gradientTransform`, a radial one, a gradient of one stop, and a missing paint server with its
  fallback.
- `clip.svg`: a clip path with its own transform, and an even-odd clip on a translucent shape.
- `aspect.svg`: a viewBox wider than its square viewport, `xMinYMax slice`.
- `inkscape.svg`: shaped like an Inkscape export: its own namespaces and attributes, a named view,
  RDF metadata, a layer as a group and an element of SVG's namespace under a prefix.
- `figma.svg`: shaped like a Figma export: `fill="none"` at the root, a rounded clip defined after
  its use, an even-odd path.

Each was compared once with Chrome's own rendering of the file against the PDF of a document
placing it at its natural size, rendered by poppler (STATUS "Placement"). Refused and malformed
inputs are written by the test itself.
