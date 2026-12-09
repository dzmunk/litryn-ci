# Explicit isolated Lua evaluation

The dependency-free frontend preserves opaque Lua sites without execution. The
optional private `litryn::luajit` target selects either pinned LuaJIT (native) or
PUC Lua 5.1.5 (native/Wasm), using the same adapter and standard Lua 5.1 C API.
An explicitly trusted [document operation](DOCUMENT_EVALUATION.md) evaluates root
setup and declared commands. The separate value operation compiles/evaluates
one caller-selected authored Lua node. Parsing, highlighting and opening a file
never grant evaluation trust. One grant covers a book (LANGUAGE "Books"): the document, every file
of its book and every library they use are one evaluation, so authorization reads every file
of the session's bank and the prompt names each file holding Lua; a grant per file could run an
ungranted file's code through a granted one. A book's setup, commands and calls may stand in any
of its files: the setup site and a command's call are each validated against, and read from, the
Source the composed result binds to their own file (`validate_own`, luajit.c); a book has one
setup, as one file has.

A grant is bound to the Lua it was given for (LANGUAGE_12 §9a "Trust"): the SHA-256 of every Lua
body the document reaches, each `\lua` and `\command` body of its own bytes and then of each file
of its bank in bank order, framed by the file's name, its count of bodies and each body's length
(`litryn_live_lua_digest`, `live_session.c`). Prose, options, values and where a body stands do
not enter it, so editing them keeps the grant; editing a body, adding one (a new `\lua`, a Lua
command, a library or chapter holding Lua) or a supplied file's new Lua lapses it, and the session
asks again before anything runs (the editor's **Trust and run this document** returns). Lua edited
back to the granted bytes, by Undo or by hand, is trusted again: the grant names bytes, not
revisions; a new grant replaces the old one. A proposed edit's graph (a plan that measures a
candidate) runs Lua only when the grant covers that candidate's own Lua. The grant lives for the
session: opening a document never restores it.

Before trust the page renders and runs nothing (LANGUAGE_12 §9a): the session composes with
`litryn_document_request.untrusted`, under which evaluation prepares no helpers and no library
setup, and each reached call of a command with a Lua body, after the same native checks of its
name, kind and place, stands as generated Content marked **Needs trust** holding the call's source
exactly (inline, the label and the call as `\verb`; `returns: blocks`, the label's paragraph and the
call as `\verbatim`). Its provenance names the call as a Lua result's does, with no binding and no
input forwarded, so it takes no caret and the editor shows its source. A story holding one is never
kept for reuse, since trusted the same key holds what its call makes. A call whose value an option
reads stands in as one of its declared kind, with warning 4010 at the call (COMMANDS "Lua-valued
options"). Only a session whose reached Lua no grant covers composes so; the publication is marked,
and facts, preflight, proof and export refuse it even after a later grant, and `litryn compile`
never composes untrusted Lua (it asks for `--evaluate`).

## Runtime and language contract

The language target is [PUC Lua 5.1](https://www.lua.org/manual/5.1/), with a common
portable admission subset enforced before either VM compiles text. Identifiers are
ASCII. LuaJIT extensions are refused: `\x`, `\u{...}`, `\z`, hexadecimal floats,
numeric separators/suffixes, labels/goto, bitwise operators, floor division and
compound assignment. `goto`, `const` and `continue` cannot be identifiers because
the pinned LuaJIT reserves them. BOM/script-file preambles, binary chunks, unknown
short-string escapes and nested level-zero long brackets are refused consistently.
Use decimal byte escapes (for example `"\065"` for A), literal UTF-8 in strings,
or long strings for literal backslashes. Strings/comments remain opaque to the
admission filter; the selected VM still owns grammar/type errors.

Existing source is never
rewritten. A refused script produces an ordinary compile diagnostic. The frontend
scanner still preserves malformed and extended spellings as opaque bytes; balanced
island recognition is not evaluation admission. VM allocation/instruction counts,
error wording and unspecified Lua behaviors are not cross-runtime identities.
Exact layout quantities continue through the native quantity API, not assumed
floating-point equivalence of arbitrary Lua programs.

`LITRYN_BUILD_LUAJIT` enables the shared optional adapter. `LITRYN_LUA_PROVIDER`
selects `luajit` (default) or `lua51`. Disabled builds need no runtime. Both providers
are vendored with source hashes/licenses and configure/build stays offline:

- [LuaJIT](../dependencies/luajit/LITRYN.md) 2.1.1788856981,
  `c6ffc141a8762b41703f9287d63d93622a13dd8f`: native Linux x86-64 GCC/Clang,
  GC64 and single-configuration builds. FFI and Lua52 compatibility are disabled;
  every fresh state's JIT is disabled before loading. `LUAJIT_NO_UNWIND` preserves
  callee-saved registers on initial-state allocation failure. Foreign exceptions
  must not cross the allocator C ABI. Generated VM files stay in the build tree.
- [PUC Lua](../dependencies/lua-5.1.5/LITRYN.md) 5.1.5: portable C VM for the
  browser engine, also selectable natively for differential/allocator tests. No
  interpreter executable, standard libraries or source patches are linked.
  Its supported configuration hook bounds numeric-to-integer conversions before
  casting, so large/nonfinite table keys retain normal VM hashing without C
  undefined behavior. Out-of-range `lua_tointeger` conversions return zero.

Both have fresh isolated states, caller-owned memory, instruction/native-call
limits, explicit trust and the same `doc` interface. This is not a full standalone
Lua installation. Neither provider exposes JIT, FFI, filesystem or network access.

A heading or figure built in Lua takes `numbering` and `start` as source does (a list built in
Lua numbers its items `{n}.` and refuses `numbering` for now); a
`numbering` string holding a brace is a format, any other a style's name (`numbering = 'roman'`,
`numbering = 'Part {n:A}'`).

`doc.page_number()` constructs generated Content holding the page's label (its number in its
[page numbering](AUTHORING.md), as `\page-number` prints it) from an explicit native
parent-instance page context. It takes no arguments, consumes normal native-call
and Content quotas, and refuses when context is unavailable. The document evaluator
supplies the one-based page position and that page's label only for resolved decorations;
ordinary prose/stories do not have a page context. Generic invocation still requires
an explicit declaration. The private standalone native request may provide an exact
nonzero u32 context and its label; zero means unavailable. Prepared replay checks both in
addition to source/setup identity. It is not an ambient browser or mutable layout query.

### Admitted subset and showing values

Scripts have Lua 5.1 syntax, tables, functions, closures and arithmetic, with the `doc`
namespace, iteration and exact maths as their only library: no `string`, `table`, `os`, `io`,
`require` or `tostring`. `pairs(t)` visits a plain table's keys in sorted order, numbers ascending
and then strings by their bytes, so a loop over a record runs the same way in every engine and
every run (LANGUAGE_12 §9a); a key of another kind (a Boolean, a table) is a script error, and so
is a table with a metatable. `ipairs(t)` visits `t[1]`, `t[2]`, ... to the first missing one.
`math` holds only what IEEE arithmetic gives exactly, the same in LuaJIT and PUC Lua: `floor`,
`ceil`, `abs`, `sqrt` (correctly rounded), `fmod` (exact), `min`, `max`, `huge` and `pi`; each
takes Lua numbers (divide a length by its unit first, `w / mm`), and the transcendental functions
(`sin`, `exp`, `log`, ...), whose last bit differs between C libraries, are not admitted. Number
formatting is pinned as `..` writes numbers (`%.14g`, below) and as `doc.show` writes values. Text is built with `..`: a `number` input is a Lua number, so `who .. ' / ' ..
copies .. ' copies'` needs no helper, and a string is plain text wherever Content is expected
(`body = "Method"`). Lua's own number text (`%.14g`) is the same in LuaJIT natively and PUC Lua
5.1 in Wasm for the values `litryn.commands` pins, including `inf`, `-inf` and `nan`; PUC Lua
writes every NaN as `nan` through the `LUA_USER_H` hook ([`src/lua51_config.h`](../src/lua51_config.h)),
as LuaJIT does. One engine difference remains: PUC Lua 5.1 shares one constant for the literals
`0` and `-0` within a function, so after a written `-0` the literal `0` is negative zero in Wasm
alone (`1/0` is then `-inf`). Compute a negative zero (`-(x * 0)`) instead of writing it.

`doc.show(value[, unit])` is a value as a string (LANGUAGE_12 §9a, amendment 9), so
`'Width: ' .. doc.show(w, 'mm')` reads as written: a
string, Lua number or boolean as Lua writes it; a length as the Lua number of its value in `unit`
(`pt`, `mm`, `cm`, `in` or `pc`; `pt` when absent) followed by the unit, so
`doc.show(9 * mm, 'mm')` is `9mm`; a percentage with `%`, an angle with `deg`; a colour, paint
or outline input as its name, or an RGB colour as source writes it, `(r: 30, g: 60, b: 90)`. A
value that needs a font size or a
measure (an `em` part, or a length and a percentage together) has no text and refuses with a
sentence naming why. Each call is one native operation.

## Request, association and lifetime

[`src/lua_runtime.h`](../src/lua_runtime.h) exposes no Lua types. Requests supply a
caller allocator, immutable source and matching authored snapshot, SourceId,
revision, byte length, selected Lua handle, mode and explicit positive limits. The
handle is snapshot-local; an offset alone is not a computation identity. Checked
raw/whole/payload queries establish ownership before any VM creation. Incomplete
islands, erroneous headers and surplus Content arguments publish INVALID_SITE.
Wrong kinds, stale associations and query failures are operational errors.

A bounded payload-only copy passes shared admission and supplies standard `lua_load`. It contains
original bytes, without outer braces, invented `return`, dedenting or following
prose. A command body is the one exception, loaded behind a one-line preamble of its input
locals and tried first as `return` plus the body ([COMMANDS](COMMANDS.md#bodies-and-helpers)). One deterministic reader block includes a complete initial BOM even across
source pieces. Binary chunks, including preamble variants, are rejected. The fixed
host chunk identifier is `=litryn-island` (a command body is `=litryn-command`), not a
caller-controlled filename, so a diagnostic's line maps into the chunk that raised it.

Compile mode loads but never runs a chunk, including an infinite loop or a valid
chunk returning an unsupported type. Evaluation requests all returns and requires
exactly one. Nil differs from zero returns. Exact Lua types export nil, Boolean,
finite binary64 Number, owned length-counted bytes, native Quantity or native Content. Strings retain embedded NUL
and invalid UTF-8. They are neither document Text nor parsed markup. Tables,
functions, threads, cdata and other userdata are unsupported exports; no Lua reference
or compiled function escapes VM teardown. Numbers are not exact native quantities.

Every call has a fresh VM/global table with **no opened libraries**.
Command calls, and the runtime oracle's single-value entry, expose the same read-only `doc` namespace described
below; a command call also gives its body its inputs as locals.
Lua syntax, local functions, closures, tables, arithmetic and loops work. There is
no `require`, loader, io/os/debug/jit/ffi/coroutine, pcall/xpcall, environment
accessor, print, clock/random, string dump or GC control. Globals disappear after
the call. No function/table/metatable constructor from a library is exposed.

Successful results and semantic refusals are immutable owned objects. Their bytes,
diagnostics and copied site/origin metadata survive VM, source and authored-result
destruction; handles remain metadata, not permission to query a destroyed snapshot.
The allocator must outlive the result. Operational failure leaves the entire caller
output unchanged. Every exit releases staged allocations and closes the VM.

## Exact native quantities

A number is a Lua number; lengths and percentages are exact native quantities (LANGUAGE_12 §9a,
amendments 8 and 10). Units are global constants in every Lua environment: `mm`, `pt`, `cm`,
`pc`, `em` and `inch` (`in` is a Lua keyword), each one unit as a native length, so `3 * mm` is an
exact length. There is one unit catalog in the native quantity module; `inch` maps the authored
`in` unit. `em` is an unresolved coefficient, not a context read. `doc` has three quantity
functions:

| Function | Meaning |
| --- | --- |
| `doc.percent(n)` | The percentage `n%` from one Lua number. |
| `doc.decimal(spelling, unit)` | The exact value of a decimal String in a source unit (`pt`, `pc`, `in`, `cm`, `mm`, `em` or `%`), read by the native literal decoder without binary64: `doc.decimal("0.1", "in")` is source `0.1in`, and `doc.decimal("0.000000000000000000254", "cm")` keeps digits a Lua number cannot. The spelling is a plain decimal, as in source; an exponent is malformed. |
| `doc.kind(v)` | `length`, `percentage` or `content`; anything else refuses. A percentage plus or minus a length is a type error; a percentage times a length is a length. |

A Lua number crossing into the native domain (an operand of quantity arithmetic, an option of a
constructor, or `doc.percent`) becomes the **nearest decimal with nine fractional digits** of its
binary64 value, ties to the even digit: the exact value printed correctly rounded, then read
exactly. So `0.1 * inch` is exactly a tenth of an inch, `(0.1 + 0.2) * inch == 0.3 * inch` although
`0.1 + 0.2 ~= 0.3`, and `(180 - 10) / 3 * mm` is the same length on every machine (LANGUAGE_12
§12). Values smaller than half a billionth become 0, and signed zero becomes native 0. Nonfinite
values are INVALID_VALUE; a whole part of 2^64 or more produces OVERFLOW. A dimensionless result,
such as one length divided by another, is a Lua number, so `a / b == 0.5` compares as Lua does.

`doc.decimal` refuses a malformed spelling (`".5"`, `"1."`, `"1pt"`, surrounding spaces) as
INVALID_VALUE, a missing unit as INVALID_VALUE, an unknown unit as source literals do, and a
non-String argument as TYPE_ERROR, each with a diagnostic naming the expected form. No locale,
rounding or Lua `tonumber` is involved. [`examples/exact-decimals.litryn`](../examples/exact-decimals.litryn)
shows the nine-digit rule and the exact route.

All quantities are immutable inline full userdata with one private locked metatable.
There are no borrowed coefficient pointers, per-value host allocations or finalizers.
The adapter checks each userdata's
exact type, size and metatable and copies native values without pointer aliasing.
Namespace and quantity field writes fail. A local variable may shadow `doc` without
changing the unit catalog or a subsequent fresh request.

Arithmetic delegates to the [native algebra](QUANTITIES.md): `+`, `-`, `*`, `/` and
unary minus preserve native result kinds, and a dimensionless result returns to Lua as a number.
Mixed number/quantity arithmetic converts the number by the nine-digit rule and preserves
operand order; a number added to a length is TYPE_ERROR (`0 * mm` is a zero length). Modulo, power, length,
concatenation and bitwise operations acquire no quantity meaning. Assignment of
an arithmetic result rebinds its target and preserves aliases to the old immutable
userdata. Equality/ordering uses native callbacks for two quantity
userdata. Different kinds compare unequal; ordering unlike kinds is TYPE_ERROR,
and contextual ordering retains CONTEXT_REQUIRED. A length never equals a number, and
ordered number/length comparisons fail in Lua before a native callback. Separate
equal values are not interchangeable table keys: Lua retains userdata key identity.

**Single-value evaluation is a runtime test entry, not a language feature.** No product path calls
`litryn_luajit_run`, and the language admits `\lua{}` only at the file root, as helpers; one
anywhere else is a located publishing refusal that runs nothing (`litryn.shared_values`). The
runtime oracle `litryn.luajit` evaluates a root chunk's returned value through this entry, natively
and in Wasm. Such a request provides one tagged ordered array of quantities or checked
authored Content bindings with
caller identity/version tokens. Checked count/size/encoding validation precedes VM
creation. Quantities are copied and Content is imported as opaque reference userdata, then
passed as chunk varargs; compile-only
mode validates and retains dependencies but creates no input userdata or `doc` API.
All provided values, including unused duplicates, have owned dependency copies in
the result. Tokens are caller claims, not authored handles or tracked reads. Returned
quantities retain this computation site's metadata, never literal edit provenance.
The result and dependency copies outlive the VM, input array and source snapshot.

```text
\lua{local width = 80 * mm; return width / 2 + 2 * mm}
\lua{return 6 * pt + em / 2}
```

The first returns Length 210/127 inch (42mm); the second returns absolute 1/12 inch
plus 1/2em. An explicit C `litryn_quantity_resolve_em` call with a 12pt basis turns
the second into 12pt. These are adapter results, never automatic property evaluation
or document output. The explicit registered callback takes one schema-bound
input table; these chunk varargs remain the separate value-operation input channel.

NATIVE_ERROR reports the original quantity outcome and the responsible operation
at the selected Lua site. It preserves TYPE_ERROR, DIVIDE_BY_ZERO, CONTEXT_REQUIRED,
INVALID_VALUE and OVERFLOW. No fabricated numeric-literal origin is reported. Native
failure is recorded before raising a nonallocating Lua error; operational allocator
errors remain sticky and take priority over semantic publication. A proven VM quota
reports VM_LIMIT, and diagnostic-copy failure publishes nothing. Failed operations
expose no usable quantity. Fixed-width native arithmetic is bounded, but native calls
are counted separately from interpreted instruction hooks. Neither is a wall clock
or process-memory limit.

## Native Content construction and exchange

The same private native [Content constructors and inspector](CONTENT_VALUES.md)
serve C callers and Lua. The optional adapter additionally exposes:

```lua
return doc.content({
    doc.text("Hello, "),
    doc.strong({body = doc.text("Litryn!")}),
})
```

After VM destruction this is a Sequence of literal Text and a Strong node owning
literal Text, with actual generation-site metadata. `doc.emph`,
`doc.strike`, `doc.format` and `doc.block` have the same one-required-Content-body
shape. Strong/Emphasis/Strike reject extra fields, and take their body as their own list too
(LANGUAGE_12 §9a): `doc.strong{ doc.forward(body), ' (deep)' }` is `doc.strong{body =
doc.content{…}}`, a String in it its text; a list and named fields do not mix. `doc.underline`
takes its body the same ways and is `\underline{…}`, `doc.format{underline = true, body = …}`;
`doc.color{color = {r = 180, g = 80, b = 40}, body = …}` is `\color(…){…}`, its `color` what
`doc.format`'s takes: an RGB record, or a colour's name (`color = 'rust'`), a built-in or a `\let`
colour of any space, printing as its ink as `\color(rust)` does (CMYK, Lab, a spot or a tint, which
Lua never spells; amendment 16), or a `\let` gradient's name (`color = 'tide'`), painting the text
as `\color(tide)` does. A library's Lua names its own colours, qualified as its ids are. `doc.nobreak` is `\nobreak{…}`, its body as `doc.strong`'s, its text
kept on one line. `doc.verb(s)` and `doc.verbatim(s)` are `\verb` and `\verbatim` of the string
`s`, every byte shown; `doc.math(s)` is inline maths `\( s \)` and `doc.equation{s, id = …,
numbering = 'arabic'}` is `\equation`, its notation parsed as source's when the call returns (a
problem in it refuses the call), numbered among the document's equations and set in the maths face
the host adds to a document holding Lua; `doc.space(kind)` and `doc.newline()` are `\space` and `\newline`; `doc.list` takes `numbering` as `\list` does (CONTENT_VALUES). `doc.format` takes an optional `style`, a
declared style's name, and the character properties `\format` takes, with underscores
(`font_family`, `font_size`, `language`, `font_weight`, `italic`, `underline`, `overline`,
`color`, `strike` as a Boolean, `math_font`, `tracking = 0.05 * em`) and the OpenType properties
as source spells them: a word (`caps = 'small'`, `figures = 'oldstyle'`, `figure_spacing =
'tabular'`, `kerning = 'none'`), a Boolean (`ligatures`, `discretionary_ligatures`, `fractions`,
`ordinals`, `swash`) or a list of set numbers (`stylistic_sets = {1, 3}`, `{}` none), and `overprint` as one of
source's words (`overprint = 'fill'`: `none`, `fill`, `stroke` or `both`). A value
source's property does not take refuses at construction. `underline`, `overline` and `strike`
are Booleans there (a `\let` line is the document's). `text_stroke` takes what source's
`text-stroke:` takes: `'none'`; a colour's or a `\let` line's name (`text_stroke = 'pen'`, a
library's own qualified as its colours are); a colour input or an RGB record, its paint; or a line
record of `paint` (one of those), `width` (a positive absolute length) and `join` (`'miter'`,
`'round'` or `'bevel'`), merging by part over the stroke the text inherits (`text_stroke = {width =
2 * pt}`). Any other part, an empty record, a Boolean or a number refuses at construction; a name
that is no colour, a gradient, a line with a part a text stroke lacks, or a line as a paint
refuses where the text is realized, as source's does. `doc.block` takes a
`style`, its composition properties flat as `\block` does, or both (`hyphenate = false`,
`word_spacing = {max = doc.percent(120)}`), and is the paragraph scope, applying text,
paragraph and composition defaults. Their validators and exact values are shared with native
services; no font context is read or resolved here. A style name is an ASCII declaration
identifier (1–63 bytes), resolved against the current publishing graph during realization.
Missing declarations and nested paragraph scopes refuse; construction and
querying never grant trust or inverse editing of generated output.
`doc` also holds the structure vocabulary of authored Content, with the forms and value
types of its source commands: [generated vocabulary](CONTENT_VALUES.md#generated-native-vocabulary)
defines `heading`, `list`, `item`, `link`, `ref`, `figure`, `caption`, `table`, `row`, `cell`
and `block` composition. `doc.fr(n)` (n a positive Lua number, its nearest nine-digit decimal) is a
table column's `fr` share, its own type: it joins no arithmetic, and `doc.kind` names it `fr`.
A table's, row's or cell's paints take the RGB record `doc.format`'s `color` takes, through the same
reader, or a colour's name.

`doc.text` takes exactly one String, validates UTF-8 and rejects U+0000. It copies
literal bytes with no markup/escape/whitespace interpretation. `doc.content` takes
exactly one ordinary dense sequence table whose actual keys are integers 1..N and
values are native Content; an empty sequence is present Content. Tables with holes,
extra keys, wrong values or metatables refuse. Command tables use raw String-key
inspection and exact types. No metamethod is invoked. Construction copies structure;
mutating a Lua table afterward cannot mutate a value. Overwritten duplicate keys or
trailing nils already absent from a Lua table are not recoverable source intent.

`doc` is a locked read-only namespace, not a registry. Each built-in command's constructor is
`doc.<name>` (LANGUAGE_12 §9a); option names write hyphens as underscores (`font_size`), and a
hyphenated key refuses with a sentence naming the underscore spelling. Content
uses a distinct locked full-userdata metatable, checked size and live builder handle.
No Number is a handle. Quantities, namespaces, strings and tables are not coerced to
Content. Returning a raw String from value evaluation exports Bytes; from a command body it is
plain text. A raw table remains unsupported.
There are no doc.strong/doc.nodes aliases or generated-source parsing services.

The hard private input interface has a kind tag and quantity or authored-binding
payload. Content bindings must name this request's actual snapshot/source and a
Content node with matching SourceId/revision/length. Chunk varargs preserve input
order; a Length and Content can be passed to `doc.format({font_size =
size, body = body})`. Inputs are not source arguments to the Lua island or the
registration binder. Compile-only validates/copies dependency metadata without
marshalling input userdata, installing services or creating a Content graph.

Results own compact immutable generated storage and all declared input dependencies,
including unused values. Dependency records contain no borrowed binding pointers.
Authored leaves identify their input ordinal and actual source/handle metadata;
forwarding never copies/reparses descendants. Repeated references have separate
ordered occurrences. Inspection after source/snapshot destruction exposes metadata
only: it does not retain or implicitly expand the original Content. Later expansion
requires a checked binding. Generated Text/wrappers retain the Lua site and native
construction identity, never invented source origins or inferred editability.

CONTENT_ERROR carries the Content outcome and actual operation, independently of
quantity NATIVE_ERROR. Invalid input, unsupported property, invalid Text and each
Content quota have explicit outcomes. Protected host errors preserve allocation
failure priority, atomic outputs and complete VM/builder cleanup. Success exports
one owned graph; no node is inserted into the document, typography or EditorView.

## Protection and finite limits

All request limits must be positive; zero never means unlimited. There is no implicit
minimum VM allowance: even a one-byte VM quota is valid and reports VM_LIMIT.

| Limit | Accounted behavior |
| --- | --- |
| Payload bytes | Refuse before copying/creating a VM if exceeded. Only the selected payload is copied. |
| VM bytes | Charge allocation capacity, alignment headers and simultaneous old/new realloc blocks. Shrink retains charged capacity; failed growth preserves the old block. |
| Instructions | Count-hook interval 1; stop at the requested poll count with INSTRUCTION_LIMIT. This bounds interpreted dispatch, not compilation or wall time. |
| Result bytes | Reject an exported String exceeding the cap; empty strings remain valid. |
| Diagnostic bytes | Copy at most the cap and report truncation; no implicit NUL terminator. |
| Input count | Bound copied native values and dependency metadata; INPUT_LIMIT precedes VM creation. Zero actual inputs is valid. |
| Native Content | Peak native storage, node/edge count, admitted text bytes and construction depth; see [Content policy](CONTENT_VALUES.md#resource-and-failure-policy). |
| Table entries | Cumulative raw key/value visits and ordered sequence-copy visits. |
| Native operations | At most N quantity/Content constructor, arithmetic, comparison or kind callbacks; the next refuses with NATIVE_LIMIT before doing its operation. |

Counters distinguish payload copying, diagnostic source scanning, successful VM
allocations/peak/live charge, adapter allocation/bytes, hook polls and output bytes.
Native callbacks, namespace lookups, installed native bindings, validated and
marshalled inputs have separate counters. Content construction/compaction and raw
table visits have separate counters; reported staging live bytes are zero after
cleanup while result_bytes records the separately owned graph. Fixed service setup installs 39 native
bindings once (21 quantity operations including `decimal`, 14 Content constructors, `forward`, `page_number`, `join` and `format`); access guards have fixed setup too. All of their
tables/closures count as VM allocation.
GC64 needs addresses below 2^47. The allocator bridge checks the complete allocated
range before returning it to Lua; an incompatible allocator is an operational
INVALID_ARGUMENT, not silently replaced by a system allocator. Caller allocation
failures remain operational errors, distinct from proven quotas. Upstream state
initialization can fail without either (for example entropy initialization); that
publishes INITIALIZATION_FAILED. LuaJIT's allocator/GC internals are pinned, not
assumed portable across all architectures.

`lua_newstate` uses upstream's protected initialization. Setup, text loading,
execution and export run inside `lua_cpcall`; execution additionally uses
`lua_pcall` with all results. Stack reservation is checked. No raising extraction
operation runs outside the protected boundary. Closing cannot encounter caller
finalizers in this library-free profile. Errors are copied only when their exact
type is String; no arbitrary tostring/metamethod is called. No returning panic
handler substitutes for protection.

With `LITRYN_ENABLE_SANITIZERS`, project code receives ASan/UBSan and the
separately built VM target C receives ASan. Its existing no-return unwind declarations
make the compiler emit `__asan_handle_no_return` before abandoning instrumented C
frames, including the direct state-initialization OOM transfer. Host build tools and
VM assembly are not sanitizer-instrumented. The upstream pin, internal unwind layout,
system allocator and JIT-off policy are unchanged. A configuration stamp forces a
clean archive rebuild when compiler, configuration or target instrumentation changes.
See the [runtime sanitizer checks](VALIDATION.md).

COMPILE_ERROR, RUNTIME_ERROR, each limit, unsupported/nonfinite result and result
arity have separate outcomes. A diagnostic may provide a chunk-relative line.
Mapping pairs CRLF and LFCR, leaves repeated equal newline bytes separate, and
reports the actual payload portion of that physical line, never an invented column.
Absent/unusable locations retain the known site/payload range. Diagnostic-copy
allocation failure is operational and publishes nothing.

Payload and allocation caps bound their stated work/storage, not all process memory
or time. Compiler work is outside instruction hooks; native stack, VM internal work,
OS entropy initialization and host allocator behavior have their own costs. No
cancellation interface, wall-clock watchdog or process isolation is provided.
The test runner has an external timeout for termination witnesses. This is **not a
security certification** for executing arbitrary hostile documents in-process.
Opening and editing without explicit trust must remain non-executing.

## Boundary ownership

The core scanner follows the pinned `src/lj_lex.c` lexical ownership without
compiling Lua. Short strings protect escaped quotes/backslashes, decimal/hex/Unicode
escapes, escaped physical newlines and `\z` whitespace. Long strings/comments
close at the first exact-level closer without nesting. Ordinary braces balance
Lua tables; only a zero-depth ordinary `}` closes the island.

Only at the actual payload start, an optional UTF-8 BOM and subsequent initial `#`
header line have the pin's special treatment. Header braces do not close the
island. These bytes are retained, not globally stripped; a later `#` has no such
ownership. Runtime OFF uses this same rule. LF, CRLF, CR and LFCR remain source
bytes. Existing lossless recovery for malformed short strings/escapes and unfinished
tables/long regions is distinct from the compiler's syntax rejection. Extra attached
Content arguments remain invalid document descendants, not another chunk.

## Consumers and remaining work

`\lua{local function sum(n) local v=0 for i=1,n do v=v+i end return v end return sum(10)}`
exports Number 55 only when explicitly selected for evaluation. `return true` and
`return "Hello"` similarly export Boolean and bytes without inserting document text.
Normal native quantity/typography consumers retain their unsupported-Lua outcomes.

Library setups run through [library commands](COMMANDS.md#library-commands), each alone in its
fresh VM; there is no Lua module or `require`, and no filesystem access. Property evaluation,
generated-object editing, dependency scheduling and persistent
VM/caching lifetimes remain unimplemented. Explicit declaration and one-input-table invocation are described in [COMMANDS.md](COMMANDS.md). See [validation](VALIDATION.md)
for the normally dispatched production corpus and work controls.

Returned Content can be passed explicitly to [native realization](CONTENT_VALUES.md#explicit-realization)
after VM teardown. That separate bounded operation owns typography/itemization and
checked occurrence mappings; it never invokes this adapter. A source reference needs
its matching live binding. Opening and typography do not execute Lua.

## Explicit command operation

`litryn_luajit_invoke` selects the root `\lua` of helpers (or none) and an ordinary authored
invocation in one checked snapshot. The helpers receive zero arguments and must return zero
values. Native binding against the declaration precedes the body, which loads as its own chunk
with the signature's fields as locals. Helpers and body share instruction/native-operation
allowances, VM allocation and Content staging. No unselected body or island executes.

The command result owns normalized bound-field metadata and copied registration
identities. Content carries a copied declaration/call descriptor and the actual invocation
origins. Its later realization copies that descriptor
once, independently of the graph/VM lifetime. Setup-created nodes remain marked as
setup fragments. No Lua AST range or generated-character source position is invented.

See [COMMANDS.md](COMMANDS.md) for the declared signature, body loading, limits, failure
and explicit selected-call source-binding contract. That operation alone does not
establish document-wide declaration visibility,
registered-to-registered dispatch, a persistent module environment or an editing lens.

## Root preparation and document evaluation

`litryn_luajit_prepare` executes a selected implementation-only chunk and publishes an
owned description of what it bound with PREPARED, without binding or returning a value.
Each request names the source [declarations](COMMANDS.md#declarations) as `declared`:
the registry starts as those, and setup only binds functions to them.
`litryn_luajit_replay` reconstructs setup in a fresh state and requires that it bound the same
implementations before binding/callback. Selected-call requests now carry independent
registry and binding caps; setup/callback instructions and native work remain cumulative.
The optional [document service](DOCUMENT_EVALUATION.md) discovers sites, drives these
operations and freezes native assembly. It is the only whole-source execution entry
point; parsing, opening, realization and typesetting never call it. Single-value
evaluation and compile-only retain their original return/capability contracts.

`doc.forward` is a bounded native Content operation restricted to the currently
executing registered call's direct supplied Content userdata. The command binder
imports that userdata through its actual normalized field; an arbitrary authored
reference, generated value, sequence, presentation or previous forward cannot acquire
permission through this API. It returns transparent Content with copied declaration
metadata and never mutates source. The separately authorized native editing session
revalidates current source before any complete-Text transaction; see
[FORWARD_EDITING.md](FORWARD_EDITING.md). Fresh callback isolation and all existing VM
limits, native operation charging and sanitizer/unwind policies remain unchanged.
