# Implementation task: the iteration-12 language

**Status: assigned 18 November 2026; slices A, B1 to B3 and R done, C and the language-core
groups in progress** (see the milestone table in
[STATUS](STATUS.md#active-implementation-assignment)). This brief describes required
work, not delivered capability. [STATUS](STATUS.md) remains the account of what works.

## 1. Purpose and authority

Implement the language designed in [LANGUAGE_12](LANGUAGE_12.md) in the engine, the
editor, the CLI, the examples and the manual. The design keeps the workflow of InDesign
and Affinity Publisher (designed pages, threaded frames, auto-flowing text, parent-page
items as decorations, layers, paragraph/character/object styles) and takes from LaTeX
its writing features (meaning-based markup, maths, numbering, cross-references,
footnotes) and a readable command syntax.

The maintainer decided the design over a long review ("previous rules should not hinder
what is best of this new iteration"; "do what is best and then implement"). Its
requirements supersede older language and model restrictions where they conflict,
including those listed in §3. There is no legacy to accommodate: a removed spelling is
an unknown name with the ordinary located diagnostic, and Open never migrates bytes.

LANGUAGE_12.md is frozen as the target. A change found necessary during implementation
is recorded in §5 (amendments) with its reason and mirrored into LANGUAGE_12.md; the
design notebook (`~/projects/litryn-language-notebook`, its own git history) is the
discussion record, not a second authority.

## 2. Work, in slices

Each slice leaves the system green on its owning CTest labels, then the native GCC/Clang
gate before review; production C still meets the release matrix in
[VALIDATION](VALIDATION.md) before acceptance. Each slice replaces a spelling everywhere at
once (sources, tests, examples, manual, editor-emitted source, SDK, protocol), keeping
cold/full and cache-off oracles. Port behaviour from the design's Rules section, never
from the reference previewer's heuristics.

| Slice | Content | Owner labels |
| --- | --- | --- |
| A. Grammar | Comment rule by body kind; `\( … \)`; prose `^{…}`/`_{…}`; brace-literal bodies of `\verb`, `\verbatim`, `\equation`; `[a, b]` lists replacing paren sequences; `auto` removed; subjects (an unnamed first argument, already admitted syntactically); `{}` after any command; escape meanings (`\-`, `\--`, `\(`); GRAMMAR.md rewritten. Accept corpus: the design's examples and drafts; reject corpus written with it. | parser |
| B1. Declarations | `\let(name: value, …)`, `\style(name, for:, base:)`, `\font("Family", …)`, `\use(name, file:)`, `\command` with a Litryn signature (Lua body or native `value:`), `\lua{…}` helpers; removal of `\define-*` | authored, parser |
| B2. Text vocabulary | `\format`, `\block`, `\verb`, `\verbatim`, `\contents`, `id:` as subject, `\list(kind:)`, `\space(kind)`, `\tab`, `\nobreak`, `\link`/`\ref` subjects; style cascade and option classes | authored, editor |
| B3. Page model | `\paginate`, `\story(through:)`, `\page`, `\spread`, `\frame` (short text frames), decorations replacing `\parent`/`\override`/`\occurrence`, `\group(layer:)`, `area:`, artworks used as `\name` | integration, editor |
| C. New capabilities | One per slice, each with editor access, a bundled example and a manual walkthrough, its design section reviewed for correctness immediately before. Candidates: line values and boxes, gradients and colour (CMYK, spot, tint, overprint), counters and numbering formats, tables, footnotes and endnotes, anchored objects and wrap, maths, typography additions (OpenType, rules, drop caps, tabs, justification ranges), includes, metadata. Order set with the maintainer from [LANGUAGE_12_CAPABILITIES](LANGUAGE_12_CAPABILITIES.md). | per slice |

## 3. Superseded and preserved rules

Superseded by the design (AGENTS.md states these as the target while slices land):
the "no markup shorthand" and "literal groups are the only opaque form" rules (now:
`\( … \)`, `^{…}`/`_{…}`, brace-literal bodies, `|` cells in rows, calls as values);
the native vocabulary list (`\code`/`\listing`, `\outline`, `\define-style`,
`\define-value`, `\define-command`, `\style(...){...}` as local formatting); the `\flow`,
`\occurrence`, `\parent`, `\override` model; manifest-plus-`doc.implement` extensions;
the W5/W6 override and reset acceptance in
[LANGUAGE_AND_EDITOR_TASK](LANGUAGE_AND_EDITOR_TASK.md) (replaced by artwork inputs,
decoration lists, fields and detaching a copy) and W7's manifest route (replaced by
`\command` signatures).

Preserved without change: source bytes as persistent authority; lossless,
non-executing parsing and lowering; explicit trust; staged bounded transactions,
reversible journal and stale-edit refusal; caller-owned allocation and C17 core rules;
exact quantities; full recomputation and cold/cache-off oracles; edit authority only
from proved authored owners; IME consent rules; and the performance and capacity
requirements of LANGUAGE_AND_EDITOR_TASK W11–W12.

## 4. Completion

The task is complete when every construct of LANGUAGE_12 the capability matrix marks
in scope is implemented, documented in the owning contracts (LANGUAGE, GRAMMAR,
AUTHORING, …, which then describe the current language and replace this brief's
target statements), reachable in the editor, covered by tests and examples, and the
release matrix passes. Constructs deferred by the maintainer are listed in ROADMAP.

## 5. Amendments

1. **`[[` in values** (slice A, 18 November 2026). `[[` always opens a literal group, also
   in value position, so a list whose first element is a list is written with a space:
   `[ [1, 2], [3] ]`. Reason: the literal group and the list both start with `[`; one
   lexical rule keeps tokenizing independent of the value's expected type.
2. **Effects are rasterized at export resolution** (maintainer, 18 November 2026). Shadow,
   glow and feather have no vector form in PDF; like InDesign, output rasterizes exactly
   those effects at the export resolution. Everything else stays vector, so the "nothing
   is rasterized" rule holds except for these three effects.
3. **Order of slice C** (maintainer, 18 November 2026): (1) line values, boxes, colour
   (CMYK, spot, tint, overprint) and gradients; (2) counters, numbering formats and
   page-dependent text; (3) typography additions (OpenType, paragraph box and rules,
   drop caps, tab stops, spans, baseline grid); (4) footnotes and endnotes, then tables;
   (5) anchored objects, then wrap, shaped frames and text on a path; (6) PDF/SVG/JPEG
   placement, spreads, binding and layers, includes; (7) shadow, glow and feather, then
   maths.
4. **`\-` and `\--` move to slice C3** (18 November 2026). A discretionary hyphen needs the
   line breaker to offer it as a break and the editor's encoder to stop writing a typed
   `--` as `-\-`, escaping only a line-start comment opener (as `\--`). Doing the grammar
   alone would turn every typed `--` into one hyphen and a soft hyphen, so the escape
   change lands with discretionary hyphenation.
5. **Command inputs as Lua locals** (slice B1e, 19 November 2026). A body sees each input as a
   local, hyphens read as underscores, so an input named like a Lua keyword, `body`, `doc` or a
   unit constant (`mm`, `pt`, `cm`, `pc`, `em`, `inch`), or two inputs whose names agree once
   hyphens read as underscores, are an error at the declaration; a command has at most 128 inputs
   (a Lua function holds at most 200 locals, and the body keeps the rest). `choice` is reserved
   with `index`, `cite`, `bibliography` and `glossary`. Reason: §9a promises the inputs as
   locals; without these rules a valid-looking signature would fail as a Lua compile error at the
   first call instead of at the declaration.
6. **A call is an operand of arithmetic** (slice B1e, 19 November 2026). §12 made a call a value
   and quantity arithmetic exact but did not say a call joins arithmetic. A call whose result is a
   quantity is an operand, `\gutter(2) + 1mm`, in a field or a shared value, and a value
   function's argument may name shared values or call further. Calls nest at most eight deep in
   one value; the ninth is refused at that call. Reason: `value:` functions exist to compute
   fields, and `margin + \gutter(2)` is their ordinary use; the depth bound keeps native
   evaluation's recursion small on every target, below the parser's own nesting limit.
7. **A tie in Lua's nine-digit decimals goes to the even digit** (slice B1e, 19 November 2026).
   §12 says "nearest decimal with nine fractional digits" without a tie rule; binary64 has exact
   ties (`2^-10` is 0.0009765625). The even last digit wins, as IEEE rounding does, computed with
   integer arithmetic so the locale and rounding mode cannot change it.
8. **Number inputs reach Lua as Lua numbers** (slice B1e, 19 November 2026). §9a says lengths and
   percentages reach Lua as exact quantity objects and does arithmetic on a number input
   (`(180 - (count - 1) * 5) / count * mm`); a `number` or `integer` input is therefore a binary64
   Lua number, exact up to 2^53. Reason: numbers then concatenate, compare and index as Lua does,
   and the nine-digit rule makes them exact again where they meet a quantity.
9. **`doc.show` and Lua's text** (slice B1e, 19 November 2026). §9a names `doc.show` ("a value
   formatted as text") without a rule. It returns a string, plain text wherever Content goes: a
   string, number or boolean as
   Lua writes it; a length as the Lua number of its value in a unit (`pt` unless given: `pt`, `mm`,
   `cm`, `in`, `pc`) followed by the unit; a percentage with `%`; a value needing a font size or
   measure refuses. The `doc.join` and printf-like `doc.format` helpers are removed: §9a lists
   neither, numbers concatenate as Lua numbers, and `doc.format` is the `\format` constructor's
   name. Reason: a length keeps no unit, so the reader names one; Lua's number text agrees across
   the two engines for the pinned values.
10. **Lua's numbers and `doc`** (slice B1e, 19 November 2026). A dimensionless value is a Lua
    number in Lua: a length divided by a length returns one, re-entering the native domain by the
    nine-digit rule. Reason: Lua 5.1 never compares a userdata with a number, so an exact scalar
    object made `a / b == 0.5` silently false. Units are only the six constants of §9a: the
    `doc.scalar`, `doc.ratio` and `doc.<unit>` functions are removed. Besides one constructor per
    built-in command (`doc.page_number` is `\page-number`), `doc` keeps `text`, `content`,
    `forward` and `show`, `percent` (§9a gives Lua no percentage spelling), `decimal(spelling,
    unit)` (exact digits past nine; the unit is required) and `kind`. A constructor takes a Lua
    number for a number option and a string wherever Content goes. Number text: NaN is `nan` on
    both engines; PUC Lua 5.1 in Wasm shares one constant for the literals `0` and `-0` in a
    function, a recorded engine difference.
11. **A Lua link's target** (slice B2c, 20 November 2026). Source tells a link's id from its address
    by kind: `\link(intro)` is a Symbol, `\link("https://…")` a String. Lua has no Symbol, so in
    `doc.link{to = …}` a target holding a colon is an address and any other an id. Source holds to
    the same rule: an address string must name its scheme (`https:`, `mailto:`), and one without
    a colon is a located error. Reason: an id cannot hold a colon, so the rule never guesses.
12. **One flat property registry** (slice B2e, 20 November 2026). Styles, `\format`, `\block` and the
    document style write properties flat, by these names (LANGUAGE_12 §6), replacing the
    `properties:`, `paragraph:` and `composition:` records:

    | Class | Name | Was | Value now |
    | --- | --- | --- | --- |
    | text | `font-family`, `font-size`, `language`, `color`, `underline`, `overline` | same | same |
    | text | `font-weight` | `strong` | 400 or 700 until variable fonts |
    | text | `italic` | `emphasis` | a Boolean (`toggle` waits) |
    | paragraph | `leading`, `break-before`, `orphans`, `widows`, `start-indent` | same | same |
    | paragraph | `space-before`, `space-after` | `before`, `after` | same |
    | paragraph | `keep-with-next` | same | a Boolean until a line count is laid out |
    | composition | `composer`, `objective`, `protrusion`, `scoring` | same | same |
    | composition | `align` | `alignment` | same symbols |
    | composition | `hyphenate` | `hyphenation: off\|auto` | a Boolean |
    | composition | `word-spacing`, `glyph-scaling`, `letter-spacing` | `word-spacing`, `font-expansion`, `tracking` | ranges `(min:, desired:, max:)`, C4c-1 |

    The justification ranges (`word-spacing`, `glyph-scaling`, `letter-spacing` as
    `(min:, desired:, max:)`) are slice C4c-1's: each part merges by name, and C4c-3 admits any
    `desired` between min and max (every line takes it; desired glyph scaling stays at 100% until
    it is built), and `letter-spacing` is a share of the face's own U+0020
    advance, InDesign's basis, which LANGUAGE_12 leaves unstated. `font-expansion` and the
    composition `tracking` are unknown names; C4c-2 makes `tracking` the character property.
    `objective`, `scoring` and `start-indent` are engine settings
    LANGUAGE_12 does not name; they keep their names. Reason: one name per property everywhere,
    and no target name on a shape the target does not have.

13. **`\contents` defaults and what waits** (slice B2f, 21 November 2026). §4 and §11 give
    `\contents(of, depth, page-numbers, entry-style, style)` without defaults. `of` defaults to
    `\heading`, so `\contents` alone lists every heading, and `depth` to 6, all levels, as
    `\outline` did. Only `\heading` is listed now: `\contents(\figure(…))` and
    `\contents(\table)` are refused at the subject until figure kinds and tables exist (C).
    `page-numbers` and `entry-style` are not admitted yet: page numbers need page references
    that settle (§13), and the entry styles' purpose, numbers at a leadered tab stop, needs C's
    tab stops; per-level entry styles also need one typography context per entry. Reason: the
    shortest common source, and no option accepted before it does what it says.
14. **What `\-` does** (slice C4d, 26 November 2026). §4 says only that `\-` is a discretionary
    hyphen. It is a break whether or not the paragraph hyphenates (`hyphenate: false` stops
    automatic breaks only), as CSS `hyphens: manual` and InDesign behave; a word holding a `\-`
    breaks only there, as CSS Text 3 requires and InDesign and TeX do; a `\-` break costs the
    automatic hyphen penalty, as TeX's `\hyphenpenalty` does. `\--` is read as the escape `\-`
    followed by a hyphen: together two hyphens, and the pair never opens a comment. Reason: an
    author writes `\-` to say exactly where a word may break, so no setting should silence it and
    no pattern should add others.
15. **`doc.fr(n)` for fractional column widths** (maintainer, 29 November 2026). Lua writes a
    table's `fr` share with a typed constructor, `doc.fr(n)` (n a positive Lua number), beside
    Lua's lengths (`16 * mm`) and percentages (`doc.percent(40)`) in `column_widths`: not a
    string such as `"2fr"` and not a reserved global `fr`. Reason: an `fr` share is typed like
    every other `doc.*` value, so a wrong one is refused where it is built; no name is taken
    from Lua code; and §9a gains one constructor, not a unit, as `fr` is a unit nowhere else
    (§1).
16. **Lua's table spellings** (slice T5b, 28 November 2026). §9a gives `doc.table`, `doc.row` and
    `doc.cell` no value spellings. A row's values are its cells (`body = {'Time', doc.cell{span =
    2, body = 'Calm'}}`), a bare cell's inline text or a `doc.cell`, never a forwarded input or a
    block, which stand in a `doc.cell`; a table's caption is placed by its position in `body`,
    first (above the rows) or last. `rotation` is a Lua number of degrees, as Lua has no angle
    unit. A paint is an RGB record, `{r = 250, g = 245, b = 230}`, read as `doc.format`'s `color`
    reads one (each channel whole, 0 to 255), or a name (a built-in or `\let` colour, a `\let`
    gradient for a fill, `'none'`), wherever a paint stands: `fill`, `alternate_fill`, a line's
    `paint`, a whole line and an edge's line (maintainer review, 28 November 2026). A line is a
    paint, a `\let` line's name or a record of its parts. CMYK, Lab and spot colours, tints and
    `dash = {}` are not spelled, as Lua spells them nowhere.
    An empty `doc.cell` is set as an empty bare cell is, one read-only no-break space line, where
    source's `\cell{}` offers a caret. Reason: each is the source form's own reading where Lua can
    spell it, and the RGB record and a name are the paint spellings Lua already shares with source.
17. **Optional element ids** (maintainer, 29 November 2026). A `\paginate` and a `\page` (on its
    own, in a spread or in a paginate's text) take their id subject only when something names
    them: `\paginate{…}`, `\page(width: 6in, height: 9in){…}`. An id-less one is `@paginateN` or
    `@pageN` inside the engine and the editor, numbered in source order among the id-less ones of
    its kind (as an id-less frame holding its own text is `@frameN`; its text is `@@paginateN`): a
    name no source can spell,
    so nothing can name it, and a pure function of the source, so a warm compile names it as a cold
    one does; the editor addresses it together with its revision, and shows it as "Paginate N" or
    by its page number. Ids stay required where the id is a declaration name (`\style`,
    `\artwork`, `\command`, `\use`) and on `\story`, whose frames are threaded by `through:`.
    Reason: the id of a producer serves only references, and common source is not made longer
    for them.
17. **`x` and `y` default to 0** (maintainer, 1 December 2026). §3's table marks a rectangle's,
    an ellipse's and a line's options "(required)" beside `x` and `y`, while §12's "Defaults and
    conflicts" requires only a line's `to` and a drawn rectangle's or ellipse's `width` and
    `height`. `x` and `y` are 0 everywhere they are admitted, on a frame, an image, a shape, a
    line, a path, an artwork's use and a group: an object that states neither stands at its
    parent's origin, and a move in the editor writes the axes it changes after the object's last
    option. Reason: the origin is the one position that means something without being stated,
    and the shortest common source states only what differs from it.
