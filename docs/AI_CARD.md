# Writing Litryn

Write UTF-8. Use only facts the writer supplies. Omit missing details or ask. Give every new document a title. Print it with `\title{…}` or set `title: "…"` on `\document` for metadata alone. Before editing an existing file, call `outline`. If it lacks a title, tell the writer and leave it untitled.

~~~litryn
\document(margin: 22mm, font-size: 11pt, leading: 15pt, space-after: 7pt)
\let(teal: #115658)
\style(for: \heading, color: teal, font-size: 15pt, leading: 18pt)

\paginate{
\title{The tool library}

\heading{Saturday opening}
Bring your membership card to the \strong{east door} between 9 and noon.

\align(center){Return each drill with its charger.}
}
~~~

## Where words go

At the root write declarations and page producers only. One optional `\document(…)` sets defaults. It has no body and makes no pages. Put prose, headings, lists and tables inside `\paginate{…}`. It fills the area inside the margins and continues on new pages. Another paginate starts a new page. Write them in reading order. For placed objects see “Fixed pages”.

In `\heading(budget, level: 2){Budget}` the command has a subject, a named option and a body. Omit unused parts. At most one unnamed value goes first. On a heading it’s an ID, on a block a style, on a link its destination. Attach parentheses directly to the name. Use commas between options and a colon after each key. Keep the opening brace attached. A blank line ends attachment. Braced text belongs in the body, except in header and footer options.

Start names with an ASCII letter, then use letters, digits and internal hyphens. Give targets unique IDs like `summer-rates`. Write symbols and names bare, strings in double quotes, booleans as `true` or `false`. Lists use square brackets. Records use parentheses. Write lengths as `18mm`, `1in`, `0.5pt` or `1.2em`, including the unit on zero. One inch is 72pt. Put spaces around binary `+` and `-`.

## Prose

Separate paragraphs with a blank line. A single line ending becomes a space. For an address use `Name\newline Street\newline Town`. Use `\blankline` for an intentionally empty paragraph. To break immediately before letters write `\newline()Town`. The empty parentheses end the command name. `\\` prints a backslash. Escape literal braces as `\{` and `\}`. Type £, $, %, &, – and — directly. Start a comment on its own line with `-- `.

Use `\strong{important}`, `\emph{emphasis}`, `\underline{sign here}`, `\strike{withdrawn}`, `\color(teal){open}` or `\format(font-size: 10pt, italic: true){small aside}` within a paragraph. Keep units together with `\nobreak{15 kg}`. Write `m^{2}` or `H_{2}O` for raised or lowered text. Markdown punctuation prints as text. For an indented quotation use `\quote{…}`.

Use `\heading` for sections and `\list` for lists. Numbered steps are a `\list(kind: numbered)`. Let Litryn number them. Never type heading, list, caption or page numbers by hand.

~~~litryn
\list(kind: numbered){
  \item{Check the label.}
  \item{Return the key.}
}
~~~

Drop `(kind: numbered)` for bullets. Only items go directly in a list. A nested list goes inside an item. Leave a blank line before and after a standalone list, quote or table.

## Typography and fonts

Defaults include A4, Tinos 12pt, leading 1.2em and 6pt after paragraphs. On `\document` set `language: "da"` for Danish hyphenation, for example. Choose `size: a5`, `size: letter` or a custom pair like `width: 148mm, height: 105mm`. One margin applies all round, or specify `margin: (top: 20mm, bottom: 24mm, left: 18mm, right: 18mm)`.

Select a family with `font-family: "House Serif"` on the document or a style. Declare project fonts at the root.

~~~litryn
\font("House Serif", file: "fonts/House-Regular.ttf")
\font("House Serif", file: "fonts/House-Bold.ttf", font-weight: 700)
~~~

Declare each static face separately, adding `italic: true` for italics. One variable font declaration without `font-weight` covers its weight range. Litryn needs real faces for bold and italic. Tinos has 400 and 700 in both upright and italic.

~~~litryn
\document(title: "Lunch menu")
\let(wine: #71253a, mist: #f5f2ef)
\style(dish, font-weight: 700, space-before: 8pt, space-after: 2pt,
  tab-stops: (at: end, align: right, leader: ". "))
\style(note, fill: mist, inset: 8pt, stroke: (left: (paint: wine, width: 2pt)))

\paginate{
\block(dish){Roast squash \tab £8.50}
Sage, brown butter and hazelnuts.

\block(note){Ask about the soup of the day.}
}
~~~

A `\format(name){…}` style takes **text properties only**, even in its base style. Keep `fill`, `inset`, `stroke` and `tab-stops` on a `\block(name){…}` style. Use `\align(center){…}` for whole paragraphs, `\align(left){…}` or `\align(right){…}` to choose a side. `start` and `end` follow text direction. Use `justify` to fill the width. Set `space-before`, `space-after` and `leading` for spacing. Give large text enough leading. Try `hyphenate: false` for short lines and `keep-with-next: 1` to hold a label with the next line. Use `\tab` for prices, omitting `leader` for a clear gap. A typed tab acts like a space.

Own options override `style: name`, then matching `for:` styles, built-in looks and inherited settings. Use `\style(for: \heading(level: 2), color: wine)` for every subheading. A variation can borrow from a named style, as in `\style(sold, base: dish, color: wine)`. Name shared colours with `\let`. Use built-in `black` and `white` directly. Avoid declaring colours named `paper`, `registration`, `black` or `white`. `color` paints text, `fill` paints a box and `inset` pads it. Use `stroke: (bottom: (paint: wine, width: 0.5pt))` for a rule below.

## Pictures and captions

Use project-relative PNG, JPEG, TIFF, SVG or PDF paths. Select a PDF page with `pdf-page: 2`. Give `\image` either `width` or `height` to keep proportions. In text, `width: 50%` takes half the available text width. On a page use a length and position with `x` and `y`. Pictures in prose are inline. Use `anchor: above` to give one its own space. Describe the picture in `alt`. Use `alt: ""` for decoration.

~~~litryn
\figure(river){
  \image("images/river.png", width: 50%, alt: "Three markers on a river bend")
  \caption{Survey points in April.}
}
We visited all three sites in \ref(river).
~~~

In running text a figure keeps one picture with its caption, above or below in source order. The label and number are automatic. `\contents(\figure)` lists figures. For a crop put the box, fit and clip on a group around the picture. In running text put `alt` on the `\group`. On a fixed page put `alt` on the `\image` as below.

~~~litryn
\group(x: 12mm, y: 12mm, width: 100mm, height: 40mm, fit: cover, clip: bounds){
  \image("images/river.png", alt: "River bend")
}
~~~

~~~litryn
\figure{
  \group(arrange: row, gap: 15mm){
    \frame(read, width: 25mm, height: 12mm, inset: 2mm, stroke: black){Read it}
    \frame(check, width: 25mm, height: 12mm, inset: 2mm, stroke: black){Check it}
    \line(from: read, to: check, stroke: (end: arrow))
  }
  \caption{Reading a file}
}
~~~

## Formulas

Write inline maths as `\(a^2 + b^2 = c^2\)`. A display is unnumbered unless requested.

~~~litryn
\equation(rms, numbering: arabic){r = \sqrt{\frac{a^2 + b^2}{2}}}
Use equation \ref(rms) for the root mean square.
~~~

Inside maths use `^` and `_` for scripts, braces for groups, `\frac` for fractions and `\sqrt` for roots. In a display `&` aligns rows and `\\` starts another row. The default maths face is STIX Two Math. `math-font` selects a family with an OpenType MATH table.

## Tables

~~~litryn
\table(costs, column-widths: [1fr, 22mm, 30mm], column-align: [left, right, right],
  header-rows: 1, cell-inset: 4pt){
  \row{Work | Hours | Amount}
  \row{Design | 4 | £160.00}
  \row{\cell(span: 2){Total} | \strong{£160.00}}
  \caption{Design costs.}
}

See \ref(costs) for the total.
~~~

Here `\ref(costs)` already prints “Table 1”. Write the reference alone, without a second “Table”.

Rows fill the same number of columns. Separate cells with `|` and write `\|` for a printed bar. Use `\cell(…){…}` for spans, exceptions or several paragraphs. A table fills its column by default. Fixed widths and percentages come first, then `fr` shares the remaining space. Allow for insets and long figures. Set `column-align` once on `\table` for all rows, one value per column or one for all. The table’s `align` places the table itself. A table that fits in a column stays whole. For longer tables `header-rows: 1` repeats the bold header.

Tables have top and bottom rules by default. For a printed form set `row-rule: black, column-rule: black, stroke: black` on the table and write `\row(min-height: 14mm){Name | | | }` for a label followed by three blank fields. Use `stroke: none` for a borderless layout. Add one optional `\caption{…}` before or after the rows. Work out totals yourself.

## Longer documents

`\title` and `\author` print where written, supply PDF metadata and are **centred by default**. Align them left with `\title(align: left){Field notes}` and `\author(align: left){Jo Lee}`, or set `\style(for: \title, align: left)` and `\style(for: \author, align: left)` at the root.

Headings enter the outline and start at level 1, bold and unnumbered. At the root write `\style(for: \heading(level: 1), numbering: "{n}")` to number sections. Use `\contents(depth: 2)` for generated contents. Refer to the heading `budget` with `\ref(budget, show: title)` or `page \ref(budget, show: page)`. Plain `\ref(budget)` needs a label. Use `\link("https://example.org"){Register}` for a link. Attach `\footnote{Source of the count.}` where its mark belongs.

On the document or paginate put `footer: {Page \page-number of \page-count}`. For left and right text use `header: {Bulletin\tab\tab June}`. Leave enough margin. Use `\break(page)` or `\break(column)` between paragraphs. Try `\paginate(columns: 2, gutter: 8mm, column-balance: true){…}` with `\block(span: all, align: center, font-size: 26pt){The Gazette}` for a full-width masthead. A deliberate column break constrains balancing. Check both column bottoms.

Separate paginates can have different margins. Page numbering continues unless you write `start: 1` on the next paginate. Use `footer: none` for an unmarked cover. It still counts. Within one flow try `footer: (first: none, rest: {\page-number})`. Generated fields have no body. Edit the heading or footer definition to change what repeats.

## Fixed pages

~~~litryn
\document(title: "Open studio", size: a5, align: center)
\style(event, font-size: 28pt, leading: 32pt, font-weight: 700)

\page{
  \rectangle(area: page, fill: #faf5e8)
  \frame(x: 14mm, y: 20mm, width: 120mm, height: 170mm, vertical-align: center){
    \block(event){Open studio}
    Sunday, 10–4
  }
}
~~~

A page holds objects in paint order, back to front. Measure x rightwards and y downwards from the top left. Give a frame its text inside braces. `text-style: event` sets its text, `style:` styles the frame itself. Fixed frames cannot spill onto another page. Enlarge a tight frame, omit height for a growing single column or return to flowing text.

A4 measures 210 × 297mm, A5 148 × 210mm. Subtract margins and gutters before sizing columns. A printed background needs an actual filled object. For an inset border use one rectangle with `stroke: (paint: wine, width: 0.4mm, position: inside)`.

## Before handing back

On edits preserve unrelated words, IDs, styles, comments and line endings. Change a shared definition only if every use should change. Use natural paragraphs, meaningful names and consistent spacing. Read the first located problem, repair its cause and recheck. Warnings can still produce a PDF. Use the `page` tool for each listed page of the latest check. Inspect contrast, rules, references and page breaks. If no picture is available, pass on the review note. Verify names, amounts and dates against the brief. Recalculate totals, rates and comparisons from the figures before describing a trend.

Other built-in commands to ask the `lookup` tool about (`litryn lookup NAME` in a terminal) — `\ellipse` `\line` `\path` `\move` `\to` `\close` `\union` `\intersect` `\subtract` `\artwork` `\body` `\choice` `\linear-gradient` `\radial-gradient` `\tint` `\spread` `\story` `\use` `\include` `\verb` `\verbatim` `\endnote` `\endnotes` `\space` `\today` `\command` `\lua`.
