# Exact native document values

Quantity syntax and lossless authored expressions already exist. The private C17
runtime in `src/quantity.c` evaluates a selected pure authored expression into exact
Scalar, Length, Ratio or Angle values. It does not resolve properties, symbols,
tokens, styles or Lua, and does not perform realization, shaping or layout.

**Lua computes Litryn values. Lua does not define Litryn values.** Units and their
algebra are immutable native language facts, independent of a scripting runtime.
No unit registry, startup initialization or external dependency is required.

## Values and unresolved context

| Kind | Exact components | Example |
| --- | --- | --- |
| Scalar | dimensionless rational | `0.5` |
| Length | absolute inches + em coefficient | `6pt + 0.5em` |
| Ratio | distinct proportional rational | `70%` = Ratio 7/10 |
| Angle | rational degrees, counter-clockwise | `22.5deg` = Angle 45/2 |

These are semantic values, not final geometry. `1em` immediately evaluates to a
Length with absolute zero and em coefficient one. `70%` immediately evaluates to a
Ratio. Neither requires a font or container. Font-size em resolves against the
parent size. Geometry has no containing measure, so a Ratio or em value refuses there.

The private `quantity.h` interface uses a kind-tagged value with an explicit Length
record. Every coefficient has a sign, unsigned 64-bit numerator and positive
unsigned 64-bit denominator, reduced to lowest terms. Zero is nonnegative 0/1. No binary
floating point, locale conversion, epsilon, rounding or nonstandard integer type
participates in native arithmetic. This private representation is not a renderer coordinate ABI.

## Checked value boundary

The private `quantity.h` also exposes canonical validation, fraction construction,
unit construction, unary negation and checked binary arithmetic on already bounded
values. These share the authored evaluator's arithmetic and unit table. Invalid C
encodings/arguments return an operational error without changing either output.
Semantic refusal changes only the outcome, leaving the value untouched. Zero
fraction denominators produce DIVIDE_BY_ZERO. Only the existing four binary
operators are accepted. The literal decoder retains its wider scratch and factor
cancellation; it does not pass through a bounded Scalar construction first.
`litryn_quantity_decimal` exposes that decoder over one byte span with an optional
catalog unit, so explicit decimal construction and authored literals cannot disagree.

The optional [Lua adapter](LUA_RUNTIME.md#exact-native-quantities) uses this boundary
for immutable userdata, native inputs and exports. Binary64 inspection belongs only
to that adapter. Ordinary Lua number arithmetic stays floating point; a number meeting a length
(`0.1 * inch`) is the nearest nine-digit decimal, and `doc.decimal("0.1", "in")` reads digits
exactly. Neither the evaluator nor the
native value helpers execute Lua or reinterpret returned strings.

The [value matrix](VALUE_MATRIX.md) lists which kinds each property admits.

Rotation has no exact rational form. A group's matrix therefore materializes once, ties-even, to
Q31.32 coefficients: sine and cosine come from a fixed integer series with no floating point, so
every host derives the same bits. Lengths in it stay exact until that one conversion, and page or
body translation still occurs once ([AUTHORING](AUTHORING.md#coordinates)).

## Shared values

`\let(margin: 0.75in)` is a root declaration naming one exact value. Its value
is a quantity expression over numbers and other shared values, and a field can read it by name or
in arithmetic:

```litryn
\let(page-width: 8.5in)
\let(margin: 0.75in)
\let(gutter: 0.25in)
\let(column: (page-width - 2 * margin - gutter) / 2)

\page(spread, width: page-width, height: 11in){
  \frame(left, x: margin, y: margin, width: column, height: 4in)
  \frame(right, x: margin + column + gutter, y: margin, width: column, height: 4in)
}
\story(a, through: [left]){First column.}
\story(b, through: [right]){Second column.}
```

**Strings, records and lists.** A value may also be a string, `\let(edition: "Third edition")`, a
record, `\let(card: (width: 30mm, height: 20mm))`, or a list, `\let(steps: [1, 2, 3])`
(LANGUAGE_12 §3). A string or a number is shown as text where its name is written as a command in
text, `\edition` or `\edition{}` before text: generated text, read-only on the page; written with
options or a body, or naming a value of another kind, it is refused where written. A record's
field is read as `name.field` where a number belongs, `width: card.width`; each field is evaluated
where it is read and counts as a read of the record, so changing the record recomposes its
readers. A field the record lacks, or a field of a value that is no record, is problem 3173 at the
name. A record whose parts are all a line's (`paint`, `width`, `dash`, …) is a line, as below.
Since `name.field` reads a record and `house.name` a library, a value and a `\use` library may not
share a name (3174, LANGUAGE_12 §12 "Names"). A field may hold a colour, a line or a string as
well as a number (`fill: card.ink`, `\card.title` as text), a library's too (`house.card.width`),
and a field reading itself, `\let(card: (w: card.w))`, is the cycle 3030 at the record. Not yet: a
field read as a list (no named-list reader exists yet); a string holds at most 255 bytes. Strings, records and lists list under Shared values as written, each editable there.

Names hold `-`, so subtraction needs spaces around its sign: `page-width - margin`. Declaration order
does not matter. A library declares values of every kind too, read as `house.margin` (LANGUAGE
"Project-local libraries"), and a value in a library reads only that library's. Nothing here measures anything: a shared value is known before layout, cannot
ask what a frame contains or how long a story ran, and is not a constraint to be solved.

**Colours.** A value may also be a colour (LANGUAGE_12 §5): `\let(rust: (r: 180, g: 80, b: 40),
pale: \tint(rust, amount: 40%), ink: black)`. Each colour is what it prints as, its ink, and the
sRGB that previews it ([LIVE_PUBLISHING](LIVE_PUBLISHING.md#print-colour)):

- `(r:, g:, b:)`, sRGB, each a whole number from 0 to 255;
- `(c:, m:, y:, k:)`, CMYK, in the document's `cmyk-profile` (device CMYK without one), and
  `(gray: p)`, that share of black ink; each share a percentage from 0% to 100% in whole
  hundredths of a percent, the ink's encoding: a finer one, `c: 12.345%`, refuses rather than
  rounds, as [VALUE_MATRIX](VALUE_MATRIX.md) says of every native encoding;
- `(l:, a:, b:)`, CIE L\*a\*b\* under D50, plain numbers: L from 0 to 100, a and b from -128 to
  127, in whole hundredths, a finer one refused;
- `(spot: "Name", fallback: (c:, m:, y:, k:))`, a spot ink, in either order: its name one to 63
  bytes of UTF-8 without NUL, neither `All` nor `None` (PDF's), and its fallback, required, a
  CMYK colour (a record or a name); the document's spot inks are every spot record its source
  holds, each name once, and a record giving a name another fallback refuses where it is read;
- the built-in `black` (K100, which text in it overprints), `white` and `paper` (no ink; `paper:`
  is pending) and `registration` (every ink), whose names no `\let` may take; another colour value
  by name;
- `\tint(colour, amount: p)`: that share of the colour's ink. Of grey and CMYK each channel, of a
  spot ink or registration its tint, so a tint of a spot stays that ink; of Lab the colour moved
  that share of the way from white (L to 100, a and b to 0); of sRGB that share of its ink over
  white, each channel rounded half up, so a 40% tint of rust is `(r: 225, g: 185, b: 169)`. A tint
  of the built-in black or white is a colour of its own (a tint of black does not overprint). Any
  exact amount is admitted: the result is computed exactly and rounded once, a share or Lab value
  to the nearest hundredth (halves away from zero), an sRGB channel to the nearest whole (halves
  up). A tint of grey is computed in its ink, so `\tint((gray: 60%), amount: 50%)` is grey 30%,
  previewed as 179 (255 × 0.7 = 178.5, rounded up), not the 178 a tint of its sRGB preview (153)
  would give; the preview itself rounds once more (LIVE_PUBLISHING, Print colour).

A field that takes a colour (a drawn shape's `fill:` and `stroke:`, a box's paint, text `color:`,
`\color(…)`) reads any of these. A colour read where a number belongs is problem 3060, and a colour
written wrongly 3059, at the part that is wrong: a share or Lab value out of range or finer than a
hundredth, a spot without
its fallback or with one not CMYK, an empty or reserved name, or a second fallback for one name;
a library's spot named like an earlier library's with another fallback is 3195 at its `\use`. A
library's styles take every colour; Lua takes sRGB records only.

**Gradients.** A value may be a gradient too: `\let(sky: \linear-gradient([pale, harbour], angle:
90deg))` or `\radial-gradient([sand, harbour])`. Its subject is a list of two to eight colours,
evenly spaced, or of `(at: 30%, color: sand)` records, every one, in order; `angle:` (degrees,
an Angle such as `90deg`, at most a full turn either way) turns a linear one counter-clockwise from pointing
right. It spans its shape's bounding box: a linear one from side to side along its angle, a radial
one from the centre to the corners, holding its end colours beyond its first and last stops. A
drawn shape's or a box's `fill:` takes one, by name or in place, and so does a whole stroke's
paint, a line's, a drawn shape's, a frame's or a column rule's: it spans the box its line
paints, a line's ends and their caps (butt ends half its width to either side of them, square
ones as far again along it, round ones half its width all round), an outline's bounds grown by
half its width when centred, by its width when aligned outside and not at all inside; an
arrowhead takes its line's. One function, `litryn_text_svg_stroke_span`, decides that box for
both writers. A box's edge, a `\let` line and a text line take none (problem 3061, which
also covers a gradient written wrongly); text's colour takes one, spanning the frame the text
stands in ([LANGUAGE](LANGUAGE.md), "Prose and formatting"); a paragraph's or a table's box stroke takes a colour
only, refused as out of range for its option. Its stops share one colour space, as
a PDF shading has: sRGB if any stop is, with grey, black-only CMYK and registration stops taken as
their previews (each is grey); else Lab; else the tints of one spot ink, or of registration; else
CMYK, with grey as its black, or grey among greys. The built-in `black`, `white` and `paper` take
the others' space (white is a spot's tint zero, black no spot's). Any other mix, sRGB beside a
chromatic CMYK colour, Lab beside CMYK, two spot inks or a spot beside black, is problem 3061 at
the first stop in another space. PDF writes an axial or radial shading in that space, its
functions' ends the stops' components exactly (a stroke's through a shading pattern in a form of
its own, whose space is the user space it is drawn in); SVG a `<linearGradient>` or
`<radialGradient>` of the previews.

**Outlines.** A value may be a geometry call, an outline: `\let(lens: \intersect{\ellipse(width:
2in, height: 2in) \ellipse(x: 1in, width: 2in, height: 2in)})`. Its lengths are exact like any
other and may read shared values; it is drawn by writing its name as a command and clips by its
name ([AUTHORING](AUTHORING.md#geometry-values-and-clipping)). Read where a number belongs it is
problem 3035, a value of the wrong kind.

**Kinds.** A value is whichever kind its expression evaluates to, with the arithmetic above. The
reading field's [admission](VALUE_MATRIX.md) applies to the result exactly as if the expression had been written
there, so a Length in an `opacity:` refuses, and a negative Length in a `width:` refuses, naming the
value's kind or sign.

**Contextual values.** A value holding `em` or `%` keeps it unresolved, whatever arithmetic combined
it; a value has no basis of its own. The field that reads it supplies the basis its property states:
`font-size` measures em against the parent font size and `opacity` a Ratio against the finished
object's alpha. Geometry has no font or containing measure, so a value holding either refuses there
and says which is missing. No basis is inferred from a neighbouring field, page or selection.

**Refusals.** Each is located at the bytes that own it, refuses the whole graph, and keeps source:
an unknown name at the name; a cycle at the first declaration reached in it; a kind or arithmetic with no result, and
overflow of the [exact domain](#arithmetic-and-outcomes), at the expression; an expression that is not
numeric at the value. A document holds as many values as it declares, library ones included (no ceiling), and every
value resolves whether or not anything reads it.

**The dependency graph.** Each name read, wherever it is read, is recorded with its bytes. The
inspector's explanations and the [retention key](LIVE_PUBLISHING.md#what-a-shared-value-invalidates) read that one graph.

## Unit semantics

**Litryn's `pt` is the DTP/PostScript point: 1/72 inch.**

| Unit | Meaning | Canonical inches per unit |
| --- | --- | --- |
| `pt` | 72 pt = 1 in | 1/72 |
| `pc` | 12 pt = 1 pc | 1/6 |
| `in` | inch | 1 |
| `cm` | 2.54 cm = 1 in | 50/127 |
| `mm` | 25.4 mm = 1 in | 5/127 |
| `em` | unresolved current font-size multiple | retained em coefficient |
| `%` | Ratio, not a Length unit | magnitude divided by 100 |
| `deg` | Angle, not a Length unit | the magnitude in degrees |

Unit names are case-sensitive. `px`, `dd`, `cc`, `sp`, `q`, `Q` and other
unknown names return `UNKNOWN_UNIT`; their syntax remains valid. `ex`, `ch`, `rem`,
`lh`, `rlh`, `vw`, `vh`, `vmin` and `vmax` return `CONTEXTUAL_UNIT_UNSUPPORTED`.
Their semantics/bases are not implemented. Modules and future Lua code cannot
redefine built-in units. No arbitrary dimensional exponents or physics library exists.

## Arithmetic and outcomes

| Operation | Result |
| --- | --- |
| unary + / - | preserves kind; acts on each coefficient |
| Scalar ± Scalar | Scalar |
| Length ± Length | Length |
| Ratio ± Ratio | Ratio |
| Angle ± Angle | Angle |
| Scalar × any kind, any kind × Scalar | scales every coefficient, preserving the other kind |
| Ratio × Length, Length × Ratio | Length: `50% * 10cm` is `5cm` |
| any kind / Scalar | scales every coefficient, preserving kind |
| Length / Length | Scalar only for proportional absolute/em coefficient pairs |
| Angle / Angle | Scalar: `90deg / 30deg` is 3 |

All other pairs return `TYPE_ERROR`, including Scalar + Ratio, Length ± Ratio (`70% - 1cm`;
LANGUAGE_12 has no mixed kind), Length × Length, Ratio × Ratio, Ratio / Ratio,
Scalar / Length, Angle ± Scalar (`15deg + 1`), Angle × Angle and Ratio × Angle.

Only an angle's field takes an Angle, and it takes nothing else (LANGUAGE_12 §12, "Values"): a
group's `rotation` and `skew` (one Angle, or an `(x:, y:)` record of them), a cell's `rotation`
and a linear gradient's `angle`. A plain number there is
the wrong type (`rotation: 30` is refused where written; Lua, which has no angle unit, gives a
generated cell's turn as a number of degrees), and every other field refuses an Angle where it is
written, so `columns: 2deg` is a located error. An identically
zero divisor in an admitted operation returns `DIVIDE_BY_ZERO`.

`12pt / 6pt`, `2em / 1em` and `(6pt + 2em) / (3pt + 1em)` return Scalar 2.
Length division checks exact proportionality without materializing potentially
overflowing cross-products. Nonproportional pairs such as `1em / 1pt` return
`CONTEXT_REQUIRED`. This algebraic quotient does not resolve any particular font size;
an identically zero Length denominator refuses before proportionality checking.

Each authored node's reduced coefficients must fit the 64-bit domain. A nonrepresentable
coefficient returns `OVERFLOW`, even if a later node could cancel it. There is no
underflow to zero. Arithmetic cancels factors before multiplication; addition uses
portable two-limb cross-products, reduces the result, then checks coefficient bounds.

Operands are visited left to right after checking the current node's shape/flags.
The first non-success stops evaluation. Malformed/recovery and nonnumeric values
(including Lua, Symbol, Content, String, Boolean, records and sequences) return
`INVALID_VALUE`. Semantic outcomes are distinct from operational `litryn_result`
errors. Only `EVALUATED` supplies a usable value.

Typed equality checks kind and canonical coefficients, independently of provenance.
It equates `72pt` and `1in`, but never Scalar 1/2 with Ratio 50%. Ordering different
kinds yields `TYPE_ERROR`. Scalar/Ratio ordering is exact. Length ordering
compares absolute coefficients only when the em coefficients match; otherwise
it conservatively returns `CONTEXT_REQUIRED`, without assuming positive font/container
sizes. Identical typed values always compare equal.

## Literal spelling and source boundary

Decoding follows existing Integer/Decimal/Quantity/Percentage spelling, including
contiguous signs, leading zeroes and decimal fractions (no exponents). It does
not discover precedence: operators and operands come only from authored nodes.
`01pt`, `1.0pt` and `1pt` are equal values with different origins. Zero remains exact
however many digits spell it. Nonzero
magnitudes outside the bounded rational domain return `OVERFLOW`.

Literal decoding has a fixed 256-bit coefficient scratch to avoid falsely rejecting
representable decimals whose unreduced coefficient exceeds 64 bits. Trailing decimal
zeroes are counted rather than accumulated. After removing them the coefficient
cannot contain both factors 2 and 5. With the catalog above, a representable negative
decimal power needs at most 67 factors of 10 (or 29 when the coefficient lacks factor
5); its coefficient is below 2^237. A nonnegative power needs fewer than 77 coefficient
bits before unit cancellation. These conservative bounds also cover percentages and
em. Thus the scratch covers all representable literal results; it is not an
arbitrary-precision semantic number type.

## Association, provenance and ownership

Evaluation borrows the authored result and source. It validates the existing authored
SourceId/revision/length association; callers must maintain the SourceId's binding to
its source object. Rebinding an ID to different bytes at the same revision is outside
that existing contract. Same-revision source compaction is compatible.

Successful results retain the supplying immutable authored result identity, its local
expression handle, whole expression origin and source entry (ID/revision/length).
Grouping and operand origins remain inspectable through that handle. Unit conversion creates no origin and copies
no source text. The caller keeps the authored result alive while inspecting provenance;
numerical equality/ordering needs only copied value fields. Future property/style
provenance can wrap this expression provenance without replacing it.

The evaluator reads only selected literal origins, using the ordered source cursor
across fragmented pieces. It never flattens source, walks unrelated owners, rescans
operators or mutates authored storage. Traversal is iterative with a caller-allocated
vector of frames, released on every return. No source cursor, syntax pointer or
temporary allocation survives in the result. Output remains untouched on operational
failure, including allocation failure and stale/mismatched source association.

Private counters record visited expression nodes, selected literal spelling extent
bytes and peak frame count; fixture/lowering/publication work is excluded. The
maintained witness varies 1/31/1023/8191 nodes and 0/100/1000 unrelated Paragraphs on
each side, plus supported unary chains and the existing parser nesting-limit recovery
refusal at 5000 unary levels. Unrelated content does not change evaluation work or
allocation attempts. Contextual-value tests also sweep allocation failure and retry.

## Explicit em materialization

`litryn_quantity_resolve_em` is a private semantic operation over Length and an already
absolute Length basis. It computes the em coefficient times the basis, then adds the
absolute component using the same bounded exact arithmetic. It returns zero em, or
explicit OVERFLOW/CONTEXT_REQUIRED; invalid rational encodings are API errors. A
non-success leaves the output Length untouched. It applies no positivity or property
policy. The [typography resolver](TYPOGRAPHY.md) uses it for font size against the parent
size and separately requires a positive result. General container materialization
remains unimplemented; horizontal layout materialization belongs to [lineflow](LINE_FLOW.md).

## Downstream boundaries

The intended pipeline is exact spelling → exact typed semantic values → style/context
resolution → deterministic fixed-point layout coordinates → renderer/device conversion.
[Horizontal lineflow](LINE_FLOW.md) now defines private signed int64 Q31.32 inches,
nearest/ties-even semantic-size materialization and per-run-fragment metric scaling.
The exact rational representation is still not the renderer coordinate ABI.

Length is not glue. [Justification](JUSTIFICATION.md) derives word-space opportunities
and accepts caller-policy stretch/shrink capacities in Q31.32 inches. Its cumulative
integer distribution shares a portable quotient/remainder helper with layout scaling;
existing nearest/ties-even size and fragment measurement remain unchanged. Neither
justification nor future microtypography rewrites authored whitespace. Capacities are
a separate layout policy, not new semantic Length arithmetic.

One native value system serves typography, spacing, figure dimensions, page geometry and
isolated Lua computation; these consumers use typed values rather than separate unit parsers.
`\hspace`, `\vspace` and `\center` do not exist.
The optional isolated Lua adapter exchanges native quantity userdata without strings or reparsing, and cannot redefine
the unit catalog; see [LUA_RUNTIME.md](LUA_RUNTIME.md).
