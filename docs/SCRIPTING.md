# Scripting

This contract owns declared commands, the optional Lua runtime, native Content values and explicit
document evaluation. What a user writes (signatures, Lua bodies, the `doc` namespace, trust,
determinism) is [LANGUAGE §9](LANGUAGE.md#9-scripting), [Commands and explicit
computation](LANGUAGE.md#commands-and-explicit-computation) and §12 "Inputs"
([Rules](LANGUAGE.md#12-rules)); this document states how the engine reads, binds, runs, constructs
and realizes it, and what it refuses.

Every section keeps these invariants:

- Parsing, lowering, highlighting, edit planning, opening, typography, realization and typesetting
  never execute Lua; the frontend keeps Lua sites as opaque bytes. Only the explicit operations
  below execute, and only under trust, which is separate from syntax and source ownership and bound
  to the Lua bytes it was given for ([Trust](#trust)). A source edit never grants it.
- Every call runs in a fresh, library-free Lua state under positive finite limits (zero never means
  unlimited); nothing flows between calls except declared inputs.
- Generated output carries no edit authority; only a body passed through `doc.forward` from the
  call's own supplied input stays editable, on its own proof
  ([EDITING](EDITING.md#forwarded-editing)).
- Results are owned and immutable and outlive the VM, source and snapshot they came from, keeping
  copied metadata only, never a snapshot or a permission to dereference one. SourceId, revision and
  length are caller associations, not content hashes. The caller allocator outlives every result.
- Operational failure (allocator, association, overflow) is sticky and leaves the caller's whole
  output unchanged; semantic refusal publishes a report and no usable partial result.
- Limits bound counted work and storage, never wall-clock time; they are no process isolation, so
  opening and editing without trust stay non-executing.

| Build option | Values | Effect |
| --- | --- | --- |
| `LITRYN_BUILD_LUAJIT` | `ON`, `OFF` (default) | The optional private `litryn::luajit` adapter. Without it no runtime links; the manifest, binding, value functions, Content values and realization still build |
| `LITRYN_LUA_PROVIDER` | `luajit` (default), `lua51` | The VM behind the one adapter ([Runtime](#runtime)) |
| `LITRYN_ENABLE_SANITIZERS` | `ON`, `OFF` | ASan/UBSan for project code and PUC Lua's C, ASan for LuaJIT's C ([Protection](#protection-and-finite-limits)) |

## Commands

A command is declared once with [`\command`](LANGUAGE.md#command): its signature is Litryn, read as
data, so completion, defaults, choices and option errors need no Lua; its braces hold the Lua that
implements it. No built-in or reserved name (LANGUAGE **Reserved names**) can be declared. Commands
reach other files only through [libraries](#library-commands).

### Declarations

`\command` is a direct-root declaration, parsed by the ordinary command grammar and read by the
VM-free owner `src/command_manifest.h`; Lua's own rules delimit its braces. Inside prose or a group
it is an ordinary call. A malformed declaration is left out and told where it is wrong, before any
Lua runs, and the others stand. A document declares any number of commands of any
length: what one evaluation reads of them is the called command's own declaration.

The options are LANGUAGE's **Signature** and `value` ([native value
functions](#native-value-functions)). A `blocks` body is block text: headings, lists, figures,
tables, equations and `\block`s stand in it as where the Lua forwards it (the result's story, a
`doc.block`, a `doc.item`). A default is literal data read with no document: a bare name stays a
symbol; a CMYK, Lab, spot or tint colour or a gradient has no default spelling; a list default holds
numbers, lengths, percentages, angles, strings, names and booleans, any number of them, never a list
or record. A length with a percentage part has no input type. Inputs become Lua locals with hyphens
as underscores. Refused at the declaration are the names [LANGUAGE §9](LANGUAGE.md#9-scripting)
refuses, more than `LITRYN_COMMAND_MANIFEST_MAX_INPUTS` (128) inputs, and a `value:` whose
operations nest past `LITRYN_COMMAND_MANIFEST_MAX_LEVELS` (128 with what the innermost is of), which
no call of it could evaluate.

A colour, paint or outline argument is read in the calling document as a field's value is. Lua
carries only a name or an RGB colour, so a CMYK, Lab, spot or tint colour, a gradient or an outline
written out in the call is refused, "reaches Lua by its \\let name"; a name of another kind is a
type error. A list argument is written out (`[gutter, 1in, edge]`) or names a `\let` list or record
field of the document (`marks: card.rules`) or a library (`marks: house.marks`), its names reading
that owner's quantities (a name that is no quantity reaches Lua unqualified). A length, percentage
or number argument may read shared values or call a value function (`\echo(w: \half(gutter))`),
evaluated in the document even for a library's command, as a value use of the call's story
(`litryn.library_commands`, `litryn.publication_locality.*`).

**Queries.** `litryn_command_manifest_collect` publishes an owned result: each command declared,
what it takes and returns, and each input's type, default and choices. A document's graph keeps its
own beside those of the libraries it uses, whose commands are named `house.note`, without trust
(`litryn_publishing_commands`): what can be written at the caret
([language server](PUBLISHING_SDK.md#language-server)) and the names a problem's quick fix offers
([walkthrough](EDITOR_GUIDE.md#declared-commands)) are read of it. The manifest links without an
interpreter (`litryn_command_manifest_tests`).

### Where a call stands

A call in text that fails, or that cannot stand where it is, is one problem and stands there as its
bytes ([LANGUAGE](LANGUAGE.md#problems-and-their-stand-ins)); all other text is set. The problem
says why: which input is wrong, or what Lua said and on which line.

The kind decides before any Lua runs. Problem 3301 is a `returns: blocks` call inside a paragraph,
"it stands on its own lines"; a `takes: inline` body holding a blank line, "its body is one
paragraph"; a call returning a value type in text, "it stands in an option value"; and a
[visual](#visual-results) evaluated as Content with no graph, "it is drawn by the publication". A
call its command's signature refuses is 3038, one with a body the command does not take, or without
the one it takes, among them; an option the command does not declare is 3018 at that option. A call
whose Lua stops with an error, or gives nothing or more than one result, is 3199, and one that meets
a [limit](#limits-of-one-call) 3435. A result of another kind than `returns:` says is 3037: so is,
after the call has run, an `inline` one holding a heading, list, figure, paragraph-level `\block` or
a visual anchored `above`, `top` or `bottom`, other than in the body of a note it makes, and a Lua
command returning text in a field. A `blocks` command may return inline text, which is a paragraph.
A call inside generated Content is placed by the command that generated it.

A call that fails leaves nothing behind. What it had made, ids among it, is dropped; and since every
call runs in a [state of its own](#admission-and-execution), nothing of the helpers' that its Lua
changed is changed for the next call. In a session it is run again as any other call is: where an
edit makes its paragraph again, never for one elsewhere. Helpers that fail are one problem (3444),
at the `\lua`: no call runs then, and each stands as its bytes. A library's are told at each of its
calls (3199). Only the document's own mistakes stand in this way: where the engine itself fails, as
without memory for it, the publication is refused whole, whichever call it was in.

### Limits of one call

One call may have 100,000 bytes of Lua (and as many of helpers), take 100,000 steps and 4 MiB of
memory, ask for 10,000 calculations and pieces of Content, and give 100,000 bytes of text
(`litryn_preview_policy`, `app/preview_policy.c`; [what each
counts](#protection-and-finite-limits)). The document's calls have no limit between them.

The first call of a command to meet one of these is problem 3435, which for a call in text says
which. No call of that command after it is run: each stands as its bytes too, or leaves its option
out, without a problem of its own. So a loop that never ends costs one limit however many calls run
into it, and what the command's calls before it gave stays, for a later call with the same arguments
as well where the graph reads them.

Which call is the first follows from the source alone, never from the edits that led to it. Values
and visuals are read with the graph, in its order: shared values', those in the options of text and
of styles, the other declarations' and the pages', then visuals standing in text, each as they are
written. The calls of commands that return text are read in the document's [reading
order](LANGUAGE.md#12-rules), a note's where its mark stands. A text that repeats (a header, a
footer, an artwork's) reads its calls by itself, once for all its pages.

No edit runs a call again that met a limit, one in its own paragraph included, while the call's
bytes stand and the paragraph is not split. An edit that makes another call the first runs all of
the document's calls again, once.

### Native value functions

`\command(gutter, inputs: (n: 1), subject: n, value: n * 4.5mm)` has no braces. `value:` is exact
arithmetic of number, integer, length or percentage inputs (another call or a `\let` name is refused
at the declaration); it excludes `takes:` and `returns:`, runs no Lua and needs no trust.
`src/command_value.h` binds `x: \gutter(2)` or `\house.gutter(2)` in the calling source and
evaluates the value in the declaring one. Such a field is a relationship, as one reading a `\let`
name is: planners refuse to overwrite it. A call is also an operand (`\gutter(2) + 1mm`), and calls
nest under `LITRYN_PUBLISHING_EVALUATION_DEPTH` ([LANGUAGE "Limits"](LANGUAGE.md#limits)). The value
reads only its inputs, so declarations never form a cycle.

### Lua-valued options

A Lua command returning a number (`integer` a whole one), length, percentage or angle stands in a
field the graph reads, also as an operand (`\paginate(margin: \inset(2))`). The graph build runs no
Lua: it binds the call and reads its value from a results table the caller passes
(`litryn_publishing_build_values`), keyed by library, command name and exact bound inputs. A call
with no value is a miss; the build continues with a stand-in of the declared kind to find every
other miss, and a graph with a miss is never ready.

Every host builds through `litryn_preview_graph` or, for a graph that composes,
`litryn_preview_graph_composing` (`app/preview_policy.c`). Trusted, it runs each miss once
(`litryn_luajit_invoke`, in a fresh environment of the declaring file's root helpers and commands,
under the preview policy's limits) and rebuilds until every reached call has a value. One table, an
entry for each distinct bound call and unbounded, serves every graph of a composition
(`litryn_content_document_context.lua_values`), those that measure a continuing story or a frame
without a height among them, so a call runs once however many graphs read it; the CLI hands over the
table its first graph filled. The editor session keeps its table across revisions
(`graph_with_results` in `live_session.c`) while the digest of the reached Lua declarations (bodies
and signatures, the document's and its bank's) and of the libraries used (qualifier, path, bytes) is
unchanged; after a refusal it starts afresh, so a kept value never decides what a cold build would
not. `lua_results_uncached` is the cache-off control; a proposal uses its own table.

Untrusted, the CLI refuses the call, problem 3198, until `--evaluate`; the editor composes from a
fresh table with a stand-in of the declared kind (one, an inch, all of the basis, no turn) and
warning 4010 at the call, and outputs nothing (a stand-in graph refusing for another reason reports
3198). A result is checked against `returns:`: a number becomes the nearest nine-digit decimal
(whole for `integer`), a quantity its exact object; another kind is problem 3037, a script error
3199, a [limit](#limits-of-one-call) 3435. A number, length, percentage or angle read after the
graph (a Content option, a style, a text command's argument: `\format(font-size: \inset(1))`) runs
with the graph's calls; the graph keeps its value by the call's bytes
(`litryn_publishing_lua_reading`), and a kept story's key holds the values its text reads and which
of its calls a limit left without one, so trust or an edited Lua recomposes it.

### Results of other kinds

A `string`, `boolean`, `symbol`, `color`, `paint`, `geometry` or `list` result is spelled as source
writes it, by the writer [visual results](#visual-results) use: a Lua string is a quoted string for
`string`, a word for `symbol`, otherwise a name (a library's own qualified) or a colour's `'#0a0ac8'`; a table an RGB record
or a list; a colour or outline input its name. The host answers the miss with that spelling
(`litryn_publishing_lua_values_draw`, a miss marked `spelled`) and the graph reads it as source,
under the spelling's own Source, where the call stands: a colour or paint field
(`fill: \ink(true)`), a `\let` or an artwork's input; a refusal stands at the call. A list or record
Lua writes out where a value is declared or an input given is problem 3274 (Lua names a `\let`
value: `return 'beat'`). Before trust it stands in as `black`, `""`, `false`, an empty list or
`none`, with 4010.

A Lua-valued call's arguments are computed before layout: numbers, lengths, angles, strings,
booleans or choices, written out or naming values no Lua computes, with no em or percent. Anything
else, or a command taking Content, a colour, a paint, an outline or a list, is problem 3197 at the
argument. A library's own value calling one is problem 3200. Another kind than a number's read after
the graph (`\color(\swatch)`) or in a field other than a colour or paint field (a list in `dash:`;
an artwork's input gives it instead) is refused as the wrong type.

### Visual results

A `returns: visual` call stands among a page's, group's or artwork's children, in text and as a
figure's picture. Its body returns one visual: `doc.rectangle`, `doc.ellipse`, `doc.line`,
`doc.image`, `doc.path`, `doc.group`, `doc.union`, `doc.intersect` or `doc.subtract`, each one table
of its source form's options, a path's, group's or Boolean shape's body as a list or one visual; a
path holds only `doc.move`, `doc.to` and `doc.close()`, which stand nowhere else. Each builds an
opaque value holding the canonical source spelling: options in name order (its `id` or an image's `file` first),
names checked, `file`, `sha256` and `alt` quoted, a length exact (a decimal in mm, pt or in when
exact, else a ratio of inches), a percentage from `doc.percent`, an angle from `doc.deg` or an
`angle` input, a colour as a name or RGB colour, a list `[…]`, a record `(…)`. Anything else, or a
value nested deeper than 16, fails the call (3199); a spelling over the result quota is a
[limit](#limits-of-one-call). `doc.place{'name', …}` uses a declared artwork (the library's own when
it declares that name, else the document's) with its `x`, `y`, layer, wrap, style and artwork
inputs, spelled as a fill's (`tint = 'sea'` in `house`'s Lua is `tint: house.sea`) and checked once
the artwork is known; a Lua string is a name, `from = 'read.right'` among them, so literal text is `doc.text('2 notes')` (other
Content fails the call). It takes no body.

The graph reads the spelling as a fragment under its own Source with the source readers, so a
generated visual and the same visual written at the call are one result (`test_generated_tables`
compares the PDF bytes), drawn inside a neutral group, its rows marked generated at the call's
origin. Its problems stand at the call, a visual the source readers refuse is that refusal there, a
result that is no visual is problem 3270, and no `#N` names a node it drew. There is no `doc.frame`:
no generated visual owns a story's text. A library's visual command draws by its qualified name, its
own colours spelled qualified (`fill = 'house-ink'` is `house.house-ink`).

A call in text or as a figure's body stands as [LANGUAGE "Anchored
objects"](LANGUAGE.md#anchored-objects) says, drawn as an unnamed artwork keyed by the call's
spelling, shared by calls spelled alike. Untrusted or unanswered, the editor sets an empty
inch-square box with 4010, the size an input of the retained story results. `anchor: above`, `top`
or `bottom` on a call is read before any declaration.

A visual Lua sets in text (in `doc.content`, a `doc.block`, a footnote) stands as the same visual
written there, and `doc.figure`'s picture may be a drawn shape or an image no authored `\image`
names. [Semantic collection](#generated-semantics) records each such visual's spelling and every
call that made it (`litryn_document_semantics_pictures`), and every graph composing the document
draws them, one unnamed artwork per spelling (an authored twin spelled alike is the same owner),
files located and decoded as an authored `\image`'s. What the graph refuses in a spelling, as it
does the same visual written there, is a problem at each call that made it, which stands as its
bytes ([PUBLISHING](PUBLISHING.md#the-graphs-builds)); an absent file only such a visual names is
one of them (3002), listed in the editor's Dependencies. A visual a second answer changes is problem
3313 at its call (`LITRYN_TYPOGRAPHY_GENERATED_UNDRAWN`: "what a call draws must not change between
runs").

### Bodies and helpers

`litryn_luajit_invoke` ([`src/lua_runtime.h`](../src/lua_runtime.h)) borrows one checked source and
snapshot, the root `\lua` of helpers (or a null site), one invocation and that source's
declarations; it scans no root and runs no unselected body, computed property or automatic
expansion. The helpers run first, with no arguments and exactly zero results; the invocation then
binds, and only then does its body load and run as its own chunk, seeing the helpers' globals, not
their locals. A call reaches Lua only when a `\command` with a body declares its name; any other
name, a helper's included, is an unknown command, decided before any Lua runs. `doc` is a
constructor namespace. A body cannot call another declared command.

A direct invocation of a name nothing declares reports “No command has this name”
at the call. Its diagnostic obeys the byte limit and carries no Lua line. The editor
uses problem 2005 for an unknown command standing in the text.

Inputs arrive as: a length, percentage or angle an exact quantity; a number or integer a Lua number
(binary64, exact to 2^53); a string or symbol a string; content Content; a list a table of its
items. A colour, paint or outline is a read-only object holding the caller's name or RGB colour,
never qualified as a library's own, which `doc.color`, `doc.format`'s `color` and a table's paints
take and `doc.show` writes; two are equal when of one kind and spelled alike. The body loads behind
a first-line preamble binding its inputs in field order (`local body,kind,level=...;`), keeping its
line numbers, and is first tried as `return` plus the body. Exactly one result is required: native
Content, or a Lua string, which is plain text.

| Misuse | Outcome |
| --- | --- |
| A helper chunk that returns a value | `LITRYN_LUAJIT_COMMAND_SETUP_ARITY` |
| A call the declarations do not name | `LITRYN_LUAJIT_COMMAND_UNKNOWN_NAME` |
| A call that does not match its signature | `LITRYN_LUAJIT_COMMAND_BINDING`, before the body runs |
| A body that does not compile | `LITRYN_LUAJIT_COMPILE_ERROR`, on the body's line |
| A result neither Content nor a string | `LITRYN_LUAJIT_COMMAND_RETURN_TYPE` |
| No result, or more than one | `LITRYN_LUAJIT_RESULT_ARITY` |

Outcomes also distinguish helper and body runtime errors and resource refusal, with the phase (setup
or callback) and the real chunk's line. A binding refusal leaves `callback_executions` at zero and
names the field, its expected kind and any choices. Helpers and body share one instruction,
native-operation, VM and Content budget; binding has its own visit, byte, depth and storage limits.
All bound fields, unused, defaulted and absent ones included, are declared dependencies, not tracked
reads. The VM dies with the operation; the result goes with live Content bindings to
[realization](#explicit-realization).

### Signatures and binding

`src/command_binding.h` is a VM-independent private boundary over authored invocations; it executes
nothing and traverses no Content descendant. Ordered fields are required Content inputs (at most
one, `body`); named fields carry the input types, a symbol field its choices. Fields normalize
ordered first, then named by byte order, into a name index (an allocation-free O(F log F) heapsort)
unique across both. Only a call's first argument may bind the subject without its name. Defaulted
and supplied values stay distinct, false and empty Content included; a field without a default is
required; Content defaults are unsupported. There is no symbol-to-string coercion or Lua-number
conversion.

Binding reads only the selected invocation's entries and value trees: Strings through the shared
authored fragment decoder (strict UTF-8, escaped NUL included), quantities through the exact
evaluator. A Content value unwraps exactly its Content child; trailing groups stay separate ordered
inputs, and descendants are neither read nor admitted, so a malformed descendant (authored
`INCOMPLETE`) is no outer argument-count error, though the realizer refuses it if reached. A Content
reference's input ordinal is its normalized field index, which pairs live bindings for realization.
The [evaluated inspector](OUTPUT.md#evaluated-preview) checks the copied association before copying
typed inputs.

Spelling and decoding work, expression depth and allocation capacity are bounded; how many fields a
signature has, and how long its text is, are the declaration's. The decoder admits each fragment
before appending or validating it, charging `max(source spelling length, decoded UTF-8 length)`
(escapes included, quotes excluded, predecoded escapes not reread). `flow.bytes` records admitted
work, `source_bytes` copies by completed calls and `decoded_bytes` successful output. An operational
decoder failure rolls back the staged String, leaves scalar outputs unchanged and keeps admitted
work charged. Bounded typography consumers apply the same rule; a NULL decoder budget keeps the
unbounded authored profile.

### Library commands

A [library](LANGUAGE.md#project-local-libraries) declares commands as a document does, with its own
helpers. `\house.note(kind: "x"){Body}` routes on its first segment to the library declared `house`
(which declares `note`; a qualified spelling is no command name) alone: an unqualified call never
reaches a library and a qualified one never the document's declarations. Binding reads the
invocation and Content inputs from the document's source; helpers, signatures and bodies come from
the library's bytes, so the generator carries the library's identity and its origins are never
reported as document offsets (`litryn_document_report.library` names a refusal's owner). Each call
runs one fresh VM with the library's helpers, prepared on its first reached call, so an unused
library costs nothing. A library's Lua names its own styles, colours and ids unqualified (`style =
'body'`); document Lua spells `style = 'house.body'`.

## Runtime

The optional private `litryn::luajit` target selects pinned LuaJIT (native) or PUC Lua 5.1.5 (native
and Wasm) behind one adapter on the standard Lua 5.1 C API
([`src/lua_runtime.h`](../src/lua_runtime.h), which exposes no Lua types). It serves the command
operation, [preparation and replay](#preparation-and-replay) and the [single-value test
entry](#single-value-evaluation). Both give caller-owned memory, instruction and native-call limits
and the same `doc` interface, with no JIT, FFI, filesystem or network access; both are vendored with
source hashes and licences, and build offline.

[LuaJIT](../dependencies/luajit/LITRYN.md) records its pin and build configuration (native Linux
x86-64 GCC/Clang, GC64, FFI and Lua52 compatibility off, `LUAJIT_NO_UNWIND`). Each fresh state's JIT
is off before loading, and foreign exceptions must not cross the allocator C ABI. GC64 needs
addresses below 2^47, which the allocator bridge checks over the whole range (an incompatible
allocator is an operational INVALID_ARGUMENT). [PUC Lua](../dependencies/lua-5.1.5/LITRYN.md) 5.1.5
is the browser engine's VM, also selectable natively for differential and allocator tests, with no
interpreter, standard libraries or source patches; its `LUA_USER_H` hook makes out-of-range
`lua_tointeger` return zero.

### Admitted subset

The target is [PUC Lua 5.1](https://www.lua.org/manual/5.1/) with a common admission subset checked
before either VM compiles. Identifiers are ASCII. Refused: `\x`, `\u{...}`, `\z`, hexadecimal
floats, numeric separators and suffixes, labels/goto, bitwise operators, floor division, compound
assignment, `goto`, `const` and `continue` as identifiers (the pinned LuaJIT reserves them), BOM and
script-file preambles, binary chunks, unknown short-string escapes and nested level-zero long
brackets. Decimal byte escapes (`"\065"`), literal UTF-8 and long strings remain. Strings and
comments are opaque to the filter; the VM owns grammar and type errors. Source is never rewritten; a
refused script is an ordinary compile diagnostic. Allocation and instruction counts and error
wording may differ between runtimes.

Each call has a fresh global table with **no opened libraries**: no `string`, `table`, `os`, `io`,
`require`, loader, debug, jit, ffi, coroutine, pcall/xpcall, environment accessor, `print`,
`tostring`, clock, random, string dump or GC control. The admitted globals are `doc`, the units,
`pairs`, `ipairs` and `math`:

- `pairs(t)` visits a plain table's keys sorted, numbers ascending then strings by bytes; a key of
  another kind, or a metatable, is a script error. `ipairs(t)` stops at the first missing index.
- `math` holds what IEEE arithmetic gives exactly in both engines: `floor`, `ceil`, `abs`, `sqrt`
  (correctly rounded), `fmod` (exact), `min`, `max`, `huge` and `pi`, on Lua numbers (`w / mm`
  first); no transcendental function.
- Number text is `%.14g`, identical natively and in Wasm for the values `litryn.commands` pins,
  `inf`, `-inf` and `nan` included (PUC Lua writes every NaN `nan` through the `LUA_USER_H` hook,
  [`src/lua51_config.h`](../src/lua51_config.h)). One difference remains: PUC Lua shares one
  constant for `0` and `-0` within a function, so after a written `-0` the literal `0` is negative
  zero in Wasm alone; compute one (`-(x * 0)`) instead.

`doc.show(value[, unit])` writes a string, number or boolean as Lua does; a length as the number of
`unit`s (`pt`, `mm`, `cm`, `in`, `pc`; default `pt`) and the unit (`doc.show(9 * mm, 'mm')` is
`9mm`); a percentage with `%`, an angle with `deg`; a colour, paint or outline input as its name, an
RGB colour as `#1e3c5a`. A value needing a font size or measure (an `em` part, a
percentage of a length) refuses, saying why. Each call is one native operation.

### Request, association and lifetime

A request names its source and snapshot by SourceId, revision and byte length and the Lua site by
its snapshot-local handle (an offset alone is no identity), checked before a VM exists. Incomplete
islands, erroneous headers and surplus Content arguments publish `LITRYN_LUAJIT_INVALID_SITE`; wrong
kinds, stale associations and query failures are operational. A book's setup site and calls are
validated against and read from the Source the composed result binds to their own file
(`validate_own` in `luajit.c`).

A bounded copy of the payload's original bytes alone (no outer braces, invented `return`, dedenting
or following prose; a command body gets its preamble and `return` attempt) passes admission and
feeds `lua_load` in one reader block holding a complete initial BOM across source pieces; binary
chunks, preamble variants included, are rejected. The chunk identifier is `=litryn-island`
(`=litryn-command` for a body), never a caller filename. Compile mode loads but never runs.
Evaluation requires exactly one return (nil differs from none) and exports nil, Boolean, finite
binary64 Number, owned length-counted bytes (embedded NUL and invalid UTF-8 kept; neither Text nor
markup), native Quantity or native Content, nothing else. No Lua reference escapes teardown; every
exit releases staging and closes the VM.

### Exact native quantities

Lengths, percentages and angles are exact native quantities. The unit globals come from the native
unit catalogue ([PUBLISHING](PUBLISHING.md#exact-values)), `inch` standing for `in` (a Lua keyword);
`em` is an unresolved coefficient.

| Function | Meaning |
| --- | --- |
| `doc.percent(n)` | The percentage `n%` |
| `doc.deg(n)` | The angle `ndeg`, which adds, subtracts and compares with angles only and scales by a number |
| `doc.decimal(spelling, unit)` | A plain decimal String in `pt`, `pc`, `in`, `cm`, `mm`, `em` or `%`, read exactly by the native literal decoder |
| `doc.kind(v)` | `length`, `percentage`, `angle`, `fr` or `content`; anything else refuses |

A Lua number entering the native domain (quantity arithmetic, a constructor option, `doc.percent`,
`doc.deg`, `doc.fr`) becomes the **nearest decimal with nine fractional digits** of its binary64
value, ties to even, so `(0.1 + 0.2) * inch == 0.3 * inch` on every machine. Below half a billionth
is 0, signed zero native 0; nonfinite is INVALID_VALUE and a whole part of 2^64 or more OVERFLOW. A
dimensionless result returns as a Lua number. `doc.decimal` refuses a malformed spelling (`".5"`,
`"1."`, `"1pt"`, an exponent, spaces) or a missing unit as INVALID_VALUE, an unknown unit as source
literals do and a non-String as TYPE_ERROR, naming the expected form; it uses no locale or
`tonumber` ([`examples/exact-decimals.litryn`](../examples/exact-decimals.litryn)).

Quantities are immutable inline userdata under one private locked metatable, with no borrowed
pointers, per-value allocations or finalizers, checked by exact type, size and metatable and copied
without aliasing. Field writes fail; a local shadowing `doc` changes no later request. `+`, `-`,
`*`, `/` and unary minus delegate to the native algebra in operand order; a number or a percentage
plus a length is TYPE_ERROR, and a percentage times a length is a length. Modulo, power, length,
concatenation and bitwise operators have no meaning. Unlike kinds compare unequal and ordering them
is TYPE_ERROR, contextual ordering keeps CONTEXT_REQUIRED, a length never equals a number, and equal
values stay distinct table keys. `LITRYN_LUAJIT_NATIVE_ERROR` reports the original outcome
(TYPE_ERROR, DIVIDE_BY_ZERO, CONTEXT_REQUIRED, INVALID_VALUE, OVERFLOW) and operation at the Lua
site, recorded before a nonallocating Lua error; allocator errors take priority, and a failed
operation exposes no value.

### Native Content construction

`doc` is a locked read-only namespace, not a registry, installed once per state with a fixed set of
native bindings (`test_luajit` pins the count, 62) charged as VM allocation, over the [Content
constructors](#content-values) C uses. Each built-in command's constructor is `doc.<name>`
([vocabulary](#generated-native-vocabulary)); a hyphenated option key refuses, naming the underscore
spelling. There are no aliases and no generated-source parsing. Tables are read by raw key with
exact types and no metamethod, and copied.

- `doc.text(s)`: exactly one String, made [generated Text](#structure-and-publication).
- `doc.content(t)`: one dense sequence with keys exactly 1..N and Content values (empty is present
  Content); holes, extra keys, wrong values or metatables refuse.
- `doc.strong`, `doc.emph`, `doc.strike`, `doc.underline`, `doc.nobreak`: one body as `body` or as
  their own list (`doc.strong{doc.forward(body), ' (deep)'}`); a list and named fields do not mix
  and extra fields refuse.
- `doc.color{color = …, body = …}` and `doc.format`'s `color`: an RGB colour (`'#1e3c5a'` or its record), a colour's name (a
  built-in or a `\let` colour of any space, printing as its ink) or a `\let` gradient's name.
- `doc.align{align = …, body = …}`: `doc.block` with its alignment alone.
- `doc.format`: an optional `style` and the character properties of `\format`, each with source's
  values and ranges ([LANGUAGE §6](LANGUAGE.md#6-styles)), but `underline`, `overline` and `strike`
  as `true` or `'none'`, `italic` a Boolean or `'toggle'`, OpenType lists as tables
  (`features = {'zero', '-calt'}`, `{}` none), and `text_stroke` as `'none'`, a colour's or `\let`
  line's name, a colour input or RGB colour, or a record of `paint`, a positive `width` (`0.05*em`
  is of the text's own size) and `join`, merging by part. A value the property does not take, an empty record, a Boolean or a
  number refuses at construction; a name that is no colour, a gradient, a line with a part a text
  stroke lacks, or a line as a paint at realization.
- `doc.page_number()` is `\page-number`, with no arguments: in a decoration, the page's label from
  an explicit page context the evaluator supplies; in a text owner's own text, a page field keyed by
  its call's place in its owner's declaration and its own place in what that call made
  (`LITRYN_SEMANTIC_PAGE_FIELD_MADE`). It is never an ambient layout query; a standalone request may
  supply a nonzero u32 decoration context and label (zero: a field), which prepared replay checks.
- `doc.fr(n)` is a column's `fr` share of a positive number, its own type joining no arithmetic.

Style names are ASCII identifiers of any length, resolved against the current graph at realization;
missing declarations and nested paragraph scopes refuse. Content is userdata under a distinct locked
metatable with a checked size and live builder handle; nothing is coerced to Content.
`LITRYN_LUAJIT_CONTENT_ERROR` carries the Content outcome and operation, apart from
`LITRYN_LUAJIT_NATIVE_ERROR`. Success exports one owned graph, inserted into nothing.

### Single-value evaluation

**A runtime test entry, not a language feature.** No product path calls `litryn_luajit_run`; a
`\lua{}` other than the root helpers is problem 3321 in a body and 3040 as a value, never run
(`litryn.shared_values`). The oracle
`litryn.luajit` evaluates one selected chunk through it, natively and in Wasm, its inputs
(quantities or checked Content bindings, with identity and version tokens) checked before the VM
exists and passed as chunk varargs. Compile-only mode copies dependency metadata only. Every
provided value, unused duplicates included, has an owned dependency copy; tokens are claims, not
tracked reads; a returned String is exported bytes, and returned quantities carry the computation
site, never edit provenance. `\lua{return 6 * pt + em / 2}` returns 1/12 inch plus 1/2em, which
`litryn_quantity_resolve_em` with a 12pt basis makes 12pt.

### Protection and finite limits

There is no implicit minimum VM allowance: a one-byte quota is valid and reports
`LITRYN_LUAJIT_VM_LIMIT`.

| Limit | Accounting |
| --- | --- |
| Payload bytes | Refused before copying or creating a VM; only the selected payload is copied |
| VM bytes | Capacity, alignment headers and simultaneous old/new realloc blocks; shrink keeps the charge, failed growth the old block |
| Instructions | Count hook interval 1, stopping **at** the requested poll count (`LITRYN_LUAJIT_INSTRUCTION_LIMIT`); compilation is outside it |
| Result bytes | An exported String over the cap is rejected; empty is valid |
| Diagnostic bytes | At most the cap copied, truncation reported, no NUL added |
| Input count | `LITRYN_LUAJIT_INPUT_LIMIT` before VM creation; zero inputs is valid |
| Native Content | Peak storage, nodes, edges, text bytes, depth ([policy](#resource-and-failure-policy)) |
| Table entries | Cumulative raw key/value and sequence-copy visits |
| Native operations | Quantity, Content, arithmetic, comparison and kind callbacks; the next past N refuses with `LITRYN_LUAJIT_NATIVE_LIMIT` before running |

Each kind of work has its own counter; staging live bytes are zero after cleanup, and `result_bytes`
records the owned graph. Caller allocation failure is operational, not a quota; an upstream
initialization failure that is neither (entropy) is `LITRYN_LUAJIT_INITIALIZATION_FAILED`.
`litryn_luajit_limited` says whether a run ended at one of these.

`lua_newstate` uses upstream's protected initialization; setup, loading, execution and export run in
`lua_cpcall`, execution also under `lua_pcall`, with stack reservation checked; no returning panic
handler substitutes. Errors are copied only when exactly a String, with no `tostring` or metamethod.
A diagnostic's chunk-relative line counts CRLF and LFCR as one break and reports that line's payload
portion, never an invented column. With `LITRYN_ENABLE_SANITIZERS` the VM's no-return unwind
declarations emit `__asan_handle_no_return` before abandoning instrumented frames; host tools and VM
assembly are not instrumented, and a configuration stamp forces a clean archive rebuild when
instrumentation changes ([VALIDATION](VALIDATION.md)).

### Lexical boundary

The [frontend](FRONTEND.md#comments-and-lua)'s non-executing scanner delimits a Lua island by the
pinned `dependencies/luajit/src/lj_lex.c` lexical rules, with the runtime on or off. A balanced
island is not admission, and extra attached Content arguments are invalid descendants, not another
chunk.

### Preparation and replay

`litryn_luajit_prepare` runs the helpers alone in a fresh state and publishes, as PREPARED, that
they ran. `litryn_luajit_replay` takes that result, refuses one of another setup, source, revision
or page number, and runs the helpers again in a fresh state of its own before the call. What a
source declares is read of its [declarations](#declarations), which every request borrows as
`declared`, and never of Lua. Binding has caps of its own; the helpers' and the body's steps and
native work are counted together.

## Content values

The private [`src/content_value.h`](../src/content_value.h) interface constructs and inspects native
values without Lua, fabricated source, parsing or layout, for C callers and the Lua adapter alike;
the authored store holds no generated value.

### Structure and publication

A builder appends Text, Sequence, Strong, Emphasis, Strike, local Style, Forward, opaque authored
references, the structure vocabulary (`LITRYN_CONTENT_HEADING` to `LITRYN_CONTENT_ENDNOTES`),
`LITRYN_CONTENT_VISUAL` and `LITRYN_CONTENT_PAGE_NUMBER` leaves. Children must belong to the builder
by a checked handle (a bad one leaves query sentinels unchanged); append validates first, so a
refusal exposes no partial node. Storage is dense arrays with no per-node allocation; an edge path
identifies an occurrence, and two edges may share one immutable value. Finalization copies reachable
nodes compactly in reverse postorder, linear and without recursion or expansion, keeping
construction identities and the builder usable. A DAG may describe exponentially many occurrences:
construction quotas do not bound rendered output.

Generated Text keeps its UTF-8 bytes exactly (empty valid; invalid UTF-8 refuses; controls are
data), with no escape decoding, trimming, normalization, whitespace collapse, comment
recognition or markup: `\strong{literal} -- note` is literal text. Text and presentation create no
Paragraphs. A presentation wrapper takes one Content value. Style takes the character properties of
`\format` (`litryn_presentation_property`) with authored typography's validation, font size keeping
its absolute and em parts, its positivity checked at resolution; Booleans keep explicit false;
duplicates refuse. Nothing is resolved or registered here.

### Provenance and references

Each node keeps the builder's generation-site descriptor (a native identity from C, or the selected
Lua site) and its construction ordinal; generated-byte offsets are never source offsets. A checked
reference binding supplies a live snapshot and matching source and Content handle; one SourceSet
entry is accepted, and foreign, stale or wrong-kind descriptors fail operationally. Validation reads
metadata only, so what the reference holds stays opaque. The leaf copies source metadata, handle,
input ordinal and caller identity and version, retaining **neither snapshot nor source bytes**: it
is inspectable but not expandable. Generation provenance never replaces reference ownership, and
input dependencies are conservative claims, not dynamic reads.

### Command provenance

The command operation attaches one copied execution descriptor (origins, evaluation identity, the
called command's name and the ordinal of its declaration, never a Lua string) to its builder before
the callback, tagging setup and callback construction per node; native and single-value graphs have
none. A document's text keeps, once for each call it shows, where the call and its command are
written and what it read ([PUBLISHING](PUBLISHING.md#realization-by-chunk)). No edit map runs from
generated Text back to a String option.

### Resource and failure policy

Builder limits (storage bytes, nodes, edges, text bytes, depth) are positive; creation below the
header cost returns LIMIT. Semantic refusals (`LITRYN_CONTENT_STORAGE_LIMIT`, `_NODE_LIMIT`,
`_EDGE_LIMIT`, `_TEXT_LIMIT`, `_DEPTH_LIMIT`, `_TABLE_LIMIT`, `LITRYN_CONTENT_INVALID_INPUT`,
`_UNSUPPORTED_PROPERTY`, `_INVALID_TEXT`) write only their outcome; no allocator callback may
reenter construction. Storage charge covers the header, retained capacity, growth overlap, the
finalization map and the result while copying, once. The text quota counts admitted bytes even when
validation refuses. In Lua the operation owns its builder across every protected callback and
longjmp, staging sequences in quota-charged VM userdata, so an error abandons no native allocation;
VM and graph memory have separate caps.

### Explicit realization

`content_realize.h` consumes a checked native root, a complete caller baseline, a positive policy
and explicit authored bindings. It shares `typography_build.h` (style resolution) with the authored
resolver and `text_flow.h`, the common paragraph and ordinary-space reducer; no authored Document or
markup round trip is fabricated. It admits native Content, authored Content, source-flow Paragraphs,
ParagraphSeparator and Text atoms; a canonical `\blankline` is a persistent empty Paragraph. Unknown
calls, Lua and malformed or unsupported structures refuse the whole operation, with no prefix
published; an inline-only slot rejects paragraph separation.

The optional document context names one live source and applies its validated root `style` record
once, before expansion; missing configuration inherits the baseline, invalid defaults refuse even
under a local override, and a reached root configuration requires the context. Bindings are indexed
once by input ordinal (duplicates invalid). Each reached reference must match its binding exactly,
else `LITRYN_CONTENT_REALIZE_UNAVAILABLE_REFERENCE`; every supplied binding is validated, unused
subtrees are not visited, and cross-source composition refuses. Forwarded Content inherits the
receiving context and enclosing generated presentation, then its own; external formatting ancestors
are not transplanted, source defaults are not reapplied per occurrence, and provenance stays with
the supplier.

#### Generated whitespace and paragraphs

Realization treats ASCII space and tab as ordinary contributions, one LF, CRLF or CR as soft
separation and a real blank line as paragraph separation, across adjacent generated runs and
transparent presentation edges (split CRLF included). Authored events stay parsed, never rescanned.
At seams ordinary contributions collapse together while authored paragraph events stay
authoritative; adjacent source-flow Paragraphs are boundary evidence, braces none. Collapse and
HardBreak suppression use the shared first-supplier rule and keep every mapping piece; ExplicitSpace
and HardBreak stay distinct. Empty or whitespace-only flow makes no empty Paragraph. A run of
control characters that are not text is one U+FFFD, and a character that ends a line a HardBreak, as
in authored text ([TEXT_COMPOSITION](TEXT_COMPOSITION.md#itemization)).

#### Occurrences and lifetime

Every expanded node has a result-local occurrence with parent and edge ordinal; shared nodes and
repeated inputs are separate occurrences, and nothing is cached by node identity. Mappings keep
authored Text and source ranges, or generated construction identity and Text-relative ranges;
occurrences hold the copied generator and reference descriptor, not per-character ancestry. Mixed
flow has no fabricated sole owner, and boundary records keep their evidence. The realization owns
all it produced; typesetting borrows it. Embedded typography keeps copied association metadata and
no snapshot pointer, so authored-only traversal declines it.

#### Consumer budgets and outcomes

Authored String properties take the decoder's per-fragment charge ([Signatures and
binding](#signatures-and-binding)). Visits, inspected and admitted bytes (charged before reading),
records, logical bytes, depth and peak storage are positive limits; exponential DAGs stop at the
visit limit. Outcomes name the cause (unavailable reference, required document context, unsupported
content or text, inline-only violation, invalid presentation, a named limit), keeping the typography
or quantity outcome and the supplier or occurrence.

### Frozen source assembly

`content_assembly.h` is the VM-free resumable assembly. It borrows one checked source and snapshot,
walks reached source and value occurrences iteratively and suspends at a generic invocation, which
the host answers with completed Content and its checked bindings; it stores no callback. Only
references the returned graph includes are expanded, so an omitted body may hold unknown calls,
malformed descendants or a looping Lua island without running or admitting them; the envelope and
supplied typed options are still validated, and authored diagnostics are neither cleared nor
certified. Reached unknown commands, nested Lua, computed options, unsupported properties and blocks
refuse; the grammar never consults the declarations.

Call values are indexed by authored handle, each owning a binding namespace, so two `body` inputs at
field zero never alias, and references validate their whole supplier descriptor. Repeated visits
reuse a value with separate occurrences and receiving contexts. Active reentry, which only the C
supply seam can create, refuses; a completed call seen again is no cycle.

The initial BOM is root [preamble](FRONTEND.md#prose-and-content), not flow: at most three bytes are
inspected (`preamble_bytes`), root WHOLE still covers them, and the next byte is column zero.
Exterior gaps between immediate authored children, proven from checked BODY and WHOLE extents,
stream through the shared bounded comment scanner and whitespace rules (`gap_bytes`); headers,
options and payloads are excluded. Outside blank lines separate paragraphs, soft newlines collapse
as spaces, a standalone call returning transparent Content makes no extra block, an empty result
between spaces leaves one, and a non-rendering metadata owner does not join its interior newlines to
exterior bytes. `SOURCE_TRIVIA` mappings describe exterior bytes without an invented Text handle.

Assembly charges queries, binding validation, every occurrence (empty ones too, without flattening),
exterior and preamble bytes and retained capacity. A completed assembly is immutable; an operational
staging failure requires rebuilding. Detached occurrences mark invocation placements and carry the
call namespace that introduced an inherited reference, which the [evaluated
preview](OUTPUT.md#evaluated-preview) copies without granting editing.

### Forwarding declarations

`doc.forward(body)` adds no visible text. It accepts only the executing call's direct supplied
Content userdata, imported through its normalized field: an arbitrary authored reference, generated
Text, sequence, presentation or forwarded value refuses. Its FORWARD node has one authored child and
a copied exact input reference, charged before publication and kept by compaction; forwarding never
reparses descendants, and plain authored returns stay read-only. Realization propagates forwarding
metadata without a typography or shaping boundary, and the detached view counts actual placements
(unmarked reuse included) before granting a unique lens, so a repeated input stays read-only. The
[forward editing](EDITING.md#forwarded-editing) host revalidates current source before a
complete-Text transaction and reevaluates only after a commit.

### Generated native vocabulary

Generated Content has authored Content's structure vocabulary: the same forms, value types, declared
styles, defaults, layout, numbering, references, tags and refusals, located at the call. Each
constructor takes one plain table of the options its settings table in
[`src/content_value.c`](../src/content_value.c) lists (`heading_settings` to `contents_settings`,
`table_options`, `row_options`, `cell_options`), admitted as its source form's ([LANGUAGE
§8](LANGUAGE.md#8-writing-details)). A [visual value](#visual-results) other than a path segment is
Content too, standing in text, a heading, a note, a cell or a block as that visual written there (a
VISUAL leaf of its spelling). Where Lua differs from source:

| Lua | Body and Lua-only rules |
| --- | --- |
| `doc.heading` | `body`; `level` 1–6, default 1 ([heading](#native-heading-content)) |
| `doc.list` | `body`, a dense sequence of `item`s; without `numbering`, a `for: \list(kind: numbered)` style's |
| `doc.item`, `doc.caption`, `doc.link`, `doc.nobreak` | `body` (`doc.nobreak` also its list); an item also `id`; a link's `target` is an address when it holds a colon, else an id |
| `doc.ref`, `doc.tab`, `doc.page_count`, `doc.page_number`, `doc.today`, `doc.endnotes` | no body ([page number](#native-content-construction)) |
| `doc.figure` | at most one picture (`doc.image`, a drawn shape, a `doc.group`, or `doc.place{'name', alt = …}`) and at most one `caption`, above when first, as `body` or its list. Without a picture the call gets warning 4601, and any caption is set |
| `doc.verb`, `doc.verbatim` | a string, alone, first or as `body`, never Content; every byte shown |
| `doc.space`, `doc.newline` | `doc.space()` or `doc.space(kind)`; `doc.newline()` |
| `doc.math` | a notation string, alone, first or as `body`, parsed as [`\( … \)`](LANGUAGE.md#maths) when the call returns (a problem in it refuses the call) |
| `doc.equation` | a notation string, first or as `body`; the host adds the maths face to a document holding Lua |
| `doc.table` | `body`, `row`s and at most one `caption`, first or last; `column_widths` of lengths, `doc.percent` and `doc.fr(n)`; `anchor` only `'above'` |
| `doc.row` | `body`, its cells: `cell`s or a bare cell's inline Content (a String its text) |
| `doc.cell` | `body`, which may hold lists and blocks |
| `doc.block` | `body`, block text as `\block`'s; `style` and its composition properties, flat |
| `doc.quote`, `doc.footnote`, `doc.endnote` | a string or Content, alone, as a list or `body`; a note also `id`, and its forwarded body stays editable; one with nothing in it holds one read-only line |
| `doc.contents` | `of` is `'heading'` (default), `'table'`, `'figure'` or `{'figure', kind = 'plate'}` |

A table's, row's or cell's records and lists are Lua tables read as source reads them: a paint an
RGB colour (`'#faf5e6'`, or `{r = 250, g = 245, b = 230}`, whole channels 0 to 255) or a name (a declared colour, a
gradient for a fill, a built-in, `'none'`); a line a paint's or `\let` line's name or a record of
parts (`{paint = 'ink', width = 0.5 * pt, dash = {2 * pt, 1 * pt}}`, or one length,
`dash = 2 * pt`); a stroke a line or a record of
edges; an inset or corner a length or a record (`{top_left = 2 * pt}`). Each value is kept flat at a
dotted key (`stroke.top.width`; as many as the table writes): an unknown part
refuses at construction, and every value gets source's admission at realization. CMYK, Lab and spot
colours, tints and `dash = {}` have no Lua spelling: name the colour with `\let`, and leave a solid
line without a dash. A bare cell (never a forwarded input or a block) is set as source sets one; an
empty bare cell or `doc.cell` is one read-only no-break space line, where `\cell{}` offers a caret.
[`test_generated_tables`](../tests/test_generated_tables.c) compares each generated table with the
source table.

`id`, `target`, `show` and `style` are Lua Strings under the source Symbol's spelling rules; in a
library `id`, `target` and `style` take the document's qualifier. A figure's image `file` is a project
path, the same in a library, located once the call has run. An unknown field, a wrong value type or
a form its source refuses fails at construction with its Content outcome; an unresolved declared
name refuses at realization. A block's composition properties are flat keys, records as tables
(`word_spacing = {min = …, desired = …, max = …}`), read by the one shared reader at realization and
inheriting as a local record's do. Markers, numbers and generated text are read-only; a generated
figure takes no caret or selection. A generated list nests at most eight levels. A generated heading
is its own paragraph scope where block text stands, never inside an item.

### Native heading Content

`doc.heading{level = 1, body = content}` is a native block heading at exact integer level 1–6, as
[`\heading`](LANGUAGE.md#heading) is. It owns one paragraph (soft breaks and inline formatting
allowed), with no text one read-only line as an empty bare cell is; multiple-paragraph, nested and
inline-only heading realization refuse.
It has a source heading's block boundaries, look ([built-in](LANGUAGE.md#built-in-looks) below its
`for: \heading` styles) and place in the [logical order](LANGUAGE.md#generated-structure).

## Evaluation

[`src/document_evaluate.h`](../src/document_evaluate.h) is the only whole-document execution entry
point, above the adapter. The caller supplies one immutable source and authored association, a
complete typography baseline, an evaluation identity and positive policies, and no setup or call
list.

### Results for document tools

The [document tools](PUBLISHING_SDK.md#document-tools) have a narrower rule than a live
editor grant. Only an opening compile explicitly requested with `litryn mcp FILE --evaluate`
can run Lua. The opening compile records typed results and failures. Checks bind each call
natively against the frozen table. A missing answer cannot reach an option evaluation, setup
or callback. The writer must add any new Lua declaration or call to the document before starting
`litryn mcp FILE --evaluate`. A failed call reports its opening error at the current location.
A refusal leaves the file alone.

Read the files again and verify the declaration digest and the identities of the libraries in use.
Any number of calls can share an answer. Match the bound values and, for Content, the exact
call bytes. When the call asks for `doc.page_number()`, distinguish a field in running text
from a label in a header or footer. A label must match the one the call saw.
Copy the typed result into the new evaluation with the new invocation and bind
authored inputs by ordinal. This preserves formatting and forwarding without carrying an
old source handle into the trial. `litryn.document_evaluate` checks the nested calls with
the opening source destroyed and observes zero VM allocations, preparations, callbacks and
instructions on reads. `litryn.mcp` compares a trial PDF with a separately evaluated proof.

### Trust

One grant covers a book ([LANGUAGE "Books: included files"](LANGUAGE.md#books-included-files)): the
document, every file of its book and every library they use are one evaluation, so authorization
reads every file of the session's bank. **What it runs…**, over the pages of a document whose Lua
has not run, opens File › Dependencies: it names each file holding Lua, says what a grant covers and
what ends it, and gives it. A book has one setup; its setup, commands and calls may stand in any of
its files. `tests/editor_trust_browser.mjs` follows one grant over a document, its chapter and its
library in either runtime.

A grant is bound to the SHA-256 of every Lua body the document reaches, its own then each bank
file's in bank order, framed by file name, body count and body length (`litryn_live_lua_digest`,
`live_session.c`); nothing else enters it. Editing or adding a body (a `\lua`, a Lua command, a
library or chapter holding Lua) or a supplied file's new Lua lapses the grant until it is given
again; Lua edited back to the granted bytes is trusted again. A new grant replaces the old. The
session digests once per revision; an edit of anything that holds no Lua body, a style as well as a
text (`litryn_authored_reuse_measurement.lua_bodies_replaced`), keeps the digest without a walk, and
`LITRYN_PARAGRAPH_EDITS=full` digests anew. A proposed edit's graph runs Lua only when
the grant covers that candidate's own Lua. Grants live for the session; opening never restores one.

A grant speaks of Lua bodies, never of the arguments a call gives them, so the page takes no call that
runs Lua from the clipboard: a paste holding one, or any Lua, is its plain text
([copied source](EDITING.md#copied-source)). Source is where such a call is written.

Before trust the session composes with `litryn_document_request.untrusted`: nothing is prepared, and
each reached Lua call, after the native checks of name, kind and place, stands as generated Content
marked **Needs trust** holding the call's source exactly (inline: the label and the call as `\verb`;
`returns: blocks`: the label's paragraph and the call as `\verbatim`). It takes no caret, and
nothing written in it is listed, numbered or a target until the grant: a heading there is the call's
source ([PUBLISHING](PUBLISHING.md#the-semantic-index-by-chunk)). A text holding one is gone on from
like any other; the grant makes it whole. An option-read call has its
[stand-in](#lua-valued-options). The publication is marked, and facts, preflight, proof and export
refuse it even after a later grant; output hosts never set `untrusted`.

### Admission and execution

The profile admits Text atoms, Content, paragraph separation, native presentation and structure
vocabulary, supported defaults, declared calls and qualified calls to declared libraries. Discovery
examines direct root children only, in any order: call visibility is root-wide. Zero or one
direct-root `\lua` holds the helpers, the first where there are two (3008 at the second). Helpers
return zero values (`return nil` is one and refuses). Helper-only, declaration-only and empty
documents succeed. Root defaults, the baseline and the declarations are validated before Lua runs.

Preparation runs the helpers in one fresh state, which says once what is wrong with them. Each
distinct reached call then runs in another fresh state: reload the exact setup payload, execute,
seal, find the called name among the declarations, bind and invoke once, so a captured counter
incremented by two calls yields `first / first`. Completed values live in an operation-local indexed
table, so a call reached through repeated Content runs once while each placement keeps its own
occurrence and receiving context; C distinct calls cost one preparation plus C replays, each charged
in full, and each result names its own command alone. The service drives the [frozen
assembly](#frozen-source-assembly) with these values and hands it to
[realization](#explicit-realization). Document defaults form one root context; local contributions
derive immutable child contexts and an unresolved em uses the immediate parent, so a shared 2em
child under 10pt and 20pt gives 20pt and 40pt without rerunning the callback.

### Generated semantics

Numbering and references span every story, so
[`litryn_publication_compile`](../app/publication_compile.h) first runs
`litryn_document_semantics_collect` when a story calls a command that makes text. The evaluated
index is made of the graph's own pieces ([The semantic index by
chunk](PUBLISHING.md#the-semantic-index-by-chunk)), but for each item with such a call in it, or
with text too deep for the graph to read: that item is assembled by itself and stated as it shows
(`src/semantic_showing.h`), stopping before realization. What it is written with counts once, where
the walk first meets it, and a note's mark each time; what a call makes counts in its place; and
what is written in a construct in error counts as written, so the rest is numbered as it would be
without the error. Realization reads the index through `document.semantics` and finds in it what a
call made by its name (`litryn_semantic_made`): the call written in the text, of those that stand in
one another the outer one, and the place among all that call puts there, in a note's body the mark's
place and one counted from the body. A call that stands as its bytes counts as one there, as the
picture does that the graph draws for a call spelled alike: whether it is drawn, which the rest of
the document decides, changes no name. The assembly names its nodes so for both, and nothing before
a call changes a name. Collection also records the [visuals Lua sets in text](#visual-results). It
runs in fresh VMs under its own debited copy of the limits and keeps no VM or Lua value. A call in
error shows nothing, and so does every call where the document's helpers failed; a total below
discards the collection, and the story's ordinary evaluation reports it in place. It holds each call that met a [limit of one
call](#limits-of-one-call) with its words, and those after it that were not run, and every story of
the document reads them there (`document.stand_ins`). A story whose evaluation ran a command's Lua
is retained and made again by its parts as any other is, and reads the index whole
([PUBLISHING](PUBLISHING.md#selected-story-paint-production)): an edit runs the calls of the
paragraphs it makes again, and those a changed number reaches.

A collection takes from an earlier one what no edit since touched, item by item
([PUBLISHING](PUBLISHING.md#the-semantic-index-by-chunk)), and runs the calls of the other items
only: a session's from its last publication's, and each further composition of one compile from the
one before, which runs none. It runs every call where an edit reached another declaration than a
`\paginate`, a `\story` or a `\page`, where it changed which of the calls it left alone are run
(another is the first of its command to meet a limit), where the project's files or the trust
differ, and wherever one of the document's totals below is limited, for the call that crosses a
total refuses the document, and which that is only running them in order can say. Hosts limit no
total. Under verify a collection made from nothing has to say the same
(`litryn_document_semantics_equal`).

### Identity and lifetime

Document identity, prepared setup, calls, bound field suppliers, graph constructions and output
occurrences stay distinct. Call and occurrence IDs are local to the result; occurrence records keep
enclosing routes, and inner generated content its own command and setup descriptor. A String option
used by `doc.text` is generated text with an input dependency, not a writable map. An empty-output
call keeps a call record without inventing text, a paragraph or a caret.

The document result owns the manifest, call values and fields and the realization; once every VM and
staging is gone, the source, snapshot and request may die. Typesetting borrows the realization and
dies before the result. Evaluation never edits or reserializes source. Old results stay inspectable
but cannot be relabelled as current. Source excerpts are validated against the still-live source's
committed revision and length (`litryn_document_validate_live_source`) before it dies; detached
getters never consult the association, and hosts copy exact bytes once into the owning publication
rather than applying old offsets to a reopened source. The [evaluated
projection](OUTPUT.md#evaluated-preview) copies a completed result for inspection beside native
paint and geometry.

### Budgets, errors and costs

Whole-request caps (`src/document_evaluate.h`) cover distinct calls, Lua work, binding work, graph
size, the flow allowance context validation, assembly and realization share, and live and peak
storage, beside each operation's own; the remaining allowances clamp each preparation or replay, and
exhaustion is a named refusal. Because the hook stops **at** the poll count, measured work needs one
spare poll. Longer source grows traversal without making each binder rescan the document; only the
current call's binding range is sorted, and duplicate ordinals refuse. A call copies its own
command's signature and no other's, so commands nothing calls cost an evaluation nothing, and raw
table slot scans are bounded by VM storage.

One allocator owner lives through every retained result, VM, binder, graph and the realization,
charging capacity and growth overlap first, so a fresh VM cannot reset peak storage; proven
exhaustion is a semantic limit. A refusal copies up to 32 first-demand call ancestors, innermost
first, with invocation ranges, and `route_truncated` reports deeper ones; the offending occurrence
is named separately. Reports name the phase (root and context, discovery, setup, binding, callback,
expansion, presentation), keep the underlying cause and known sites and lines, and invent no
definition column or edit position. No VM or call result outlives an evaluation; only the graph's
[option results](#lua-valued-options) persist in a session.
