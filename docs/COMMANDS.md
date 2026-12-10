# Native command signatures and binding

A command is declared once with `\command`: its signature is Litryn, read as data, and its
braces hold the Lua that implements it. Completion, defaults, choices and option errors all read
the signature, without running Lua.

The native catalog has no `tokens`, `namespace`, `include` or `field` built-ins. These
spellings are ordinary generic invocations: a declared command can use them; otherwise
evaluation reports an unresolved command. `index`, `cite`, `bibliography` and `glossary` are
set aside for planned built-ins, and `choice` belongs to input declarations; none of them can
be declared. Their source bytes remain
losslessly stored. Commands reach other files only through
[project-local libraries](#library-commands).


`src/command_binding.h` is a VM-independent, private boundary over existing authored
invocations. It does not change parsing, execute computation or traverse Content descendants.

A signature owns copied descriptors and defaults. Ordered fields are required Content inputs
(a declaration has at most one, `body`); named fields have distinct string, boolean, number,
length, percentage or content types, and a symbol field may carry its choices. A named content field has no call spelling yet: text in braces is no option value (`CONTENT_VALUE`), and whether a `[[…]]` literal supplies one is an open question (STATUS). Fields normalize
with the ordered ones first, then named ones by byte order. A sorted name index checks uniqueness
across both channels and resolves source keys. At most one named field is the subject: a call's
first argument may omit its name and binds to it, and only the first may. Defaulted and
supplied values remain distinct, including false and empty Content; a field without a default
is required. Content defaults are unsupported. No symbol-to-string coercion or Lua-number
conversion is performed.

Binding reads only the selected invocation's entries and selected value trees.
Strings use the shared authored fragment decoder with strict UTF-8, including
escaped NUL. Quantities use the existing exact evaluator. Content values unwrap
exactly their actual Content child; trailing groups remain separate ordered inputs.
Their descendants are neither read nor admitted for rendering by binding.
Authored `INCOMPLETE` and construct completeness aggregate missing descendant
syntax. Admission therefore checks local issues/recovery entries and the supplied
Content envelopes separately; a malformed descendant does not become an outer
argument-count/header error. The realizer still refuses that descendant if reached.

Each bound field retains its normalized descriptor, presence, source entry ordinal,
Binding/value origins and handles, or copied default. A Content reference's input
ordinal is its normalized field index; clients use that record when pairing live
source/snapshot bindings for realization. Handles and origins are snapshot metadata,
not retained snapshots or generated-text editing authority. The owned binding table
and Strings remain inspectable after the source and input signature die.

All limits are positive. Field count, spelling/decoding work, expression depth and
native allocation capacity have explicit bounds. Allocation accounting includes
staging capacity and overlapping vector growth. Semantic refusal publishes a report
without a usable binding; operational failures leave the complete output untouched.
The caller allocator must remain alive through result destruction.

The shared String decoder admits each fragment against the byte allowance before
appending or validating its output: the charge is the larger of its source-spelling
length and decoded UTF-8 length. This includes known escapes, Unicode escapes and
escaped NUL; quotes are not String fragments. Predecoded escapes require no source
reread. `flow.bytes` records admitted work, `source_bytes` records actual copies
published by completed decoding calls, and `decoded_bytes` records successful decoded
output. They are deliberately different counters. An operational decoder failure
rolls back the staged String and leaves scalar outputs unchanged; admitted budget
work remains charged.
The same rule applies to bounded local/default typography consumers. A NULL decoder
budget retains the ordinary unbounded authored-service profile.

## Declarations

`\command` is a direct-root declaration in the reserved catalog: the ordinary command grammar
with registry-independent parsing, read by the VM-free owner `src/command_manifest.h`. Its name
is the subject, written first. Its body, in braces, is Lua: the parser reads it with Lua's own
rules (strings, long brackets and comments decide where it ends), lowering records its payload
origin, and nothing in the declaration executes.

```litryn
\command(note, inputs: (kind: \choice([info, warn]), gap: 6pt, level: integer),
  subject: kind, takes: inline){
  return doc.format({
      font_size = gap + 5 * pt,
      body = doc.content({doc.text(kind .. ': '), body}),
  })
}

\story(s, through: []){\note(warn, level: 2){Check the proof}}
```

| Option | Value | Meaning |
| --- | --- | --- |
| subject (first) | Name | The command name; valid, not built-in or reserved, declared once |
| `inputs` | Record | One entry per input, below |
| `subject` | Name | The input a call writes first without its name |
| `takes` | `none` (default), `inline`, `blocks` | The body a call takes; the Lua sees it as `body`. An `inline` body is one paragraph |
| `returns` | `inline` (default), `blocks`, `visual`, or a value type | What a call produces. A `blocks` call stands on its own lines; an `inline` result holds no heading, list, figure or `\block`; a value type (any input type name but `content`: `length`, `color`, `list`, ...) stands in option values |
| `value` | Arithmetic of the inputs | A native value function, instead of a Lua body |

`takes:` and `returns:` are enforced at the call (LANGUAGE_12 §9a). Before any Lua runs, a
command that returns blocks written inside a paragraph (beside text, or inside `\strong` and the
like) is refused there, "it stands on its own lines", and a `takes: inline` body holding a blank
line is refused, "its body is one paragraph". After the call runs, an `inline` command whose result
holds a heading, list, figure or paragraph-level `\block` is refused at the call; a `blocks`
command may return inline text, which is a paragraph. A body given to a command that takes none,
or missing from one that takes one, is a binding refusal as before. A call inside generated
Content is placed by the command that generated it.

An input's value decides it. A type name means required: `length`, `percentage`, `angle`,
`number`, `integer`, `string`, `boolean`, `symbol`, `color`, `paint`, `geometry`, `content` or
`list` (LANGUAGE_12 §12 "Inputs"). `\choice([a, b])` is one of those names, the first the
default. Any other value is the default and gives the type: a string, a boolean, a number, a
length, a percentage, an angle (`8deg`), a list (`marks: [1pt, 3pt]`), an RGB colour record
(`ink: (r: 30, g: 60, b: 90)`), or a bare name for a symbol (`tone: sand`). A default must be
literal data, read with no document: a bare name stays a symbol, since what it names is known only
in the calling document, and another colour (CMYK, Lab, a spot, a tint) or a gradient has no
default spelling. A length with a percentage part has no input type. A list holds numbers,
lengths, percentages, angles, strings, names and booleans, at most 256 of them; a list or record
inside is refused at the declaration.

A colour, paint or outline argument is read in the calling document, as a field's value is: a
colour is a `\let` colour of any space, a record's field holding one or a built-in colour, by name,
or a colour written out; a paint is a colour or a `\let` gradient; an outline is a `\let` outline
(`badge: lens`). Lua carries a name and an RGB colour only (amendment 16): a CMYK, Lab, spot or
tint colour, a gradient or an outline written out in the call is refused there, "reaches Lua by its
\\let name", and a name of another kind is a type error. A list argument is written out, its names
reading the document's quantities (`[gutter, 1in, edge]`: a shared length, a length and a name), or
names the document's own `\let` list or a record's list field (`marks: rules`, `marks:
card.rules`), or a library's (`marks: house.marks`, `house.card.rules`), whose names read the
library's own quantities, as its `\let` reads them; a name item that is no quantity still reaches
Lua as the library spells it, unqualified. Each such name is a value use of the call's story,
so changing the value, or the library, re-evaluates it (`litryn.library_commands`).

A call's length, percentage and number arguments may read the document's shared values or call
a value function, as a field's do: `\echo(w: gutter)`, `\echo(w: \half(gutter))`. They are
evaluated in the document, for a library's command too, and a story holding such a call is
re-evaluated when the value changes (`litryn.publication_locality`).

An input becomes a Lua local, hyphens read as underscores (`font-size` is `font_size`), so
names that collide once mapped, Lua keywords, `body`, `doc` and the unit names `mm`, `pt`,
`cm`, `pc`, `em` and `inch` are refused at the declaration.

**Native value functions.** `\command(gutter, inputs: (n: 1), subject: n, value: n * 4.5mm)`
has no braces: its `value:` is exact arithmetic of its inputs (numbers, operators and the input
names; anything else, including another call or a `\let` name, is refused at the declaration),
and its inputs are numbers, integers, lengths or percentages. It excludes `takes:` and
`returns:`. It runs no Lua, so a document or library whose commands are all value functions
needs no trust and prepares no VM. Its result is a value, so it stands in an option value: a
field written `x: \\gutter(2)` or `x: \\house.gutter(2)` is computed by `src/command_value.h`,
which binds the call in the calling source and evaluates the value in the declaring one with the
bound inputs as its names. The field is then a relationship, like one reading a `\\let` name:
planners refuse to overwrite it, and the inspector says it reads a value function. In text a value
function is refused at the call, natively, and in a field a command with a Lua body that returns
text is refused as the wrong kind (3037). A call is also an operand of arithmetic, in a field or a shared value:
`x: \\gutter(2) + 1mm`. Where a field reads shared values, an argument may too, or call another
value function: `\\gutter(cols)`, `\\gutter(\\gutter(1) / 1mm)`. Calls nest at most eight deep
(`LITRYN_PUBLISHING_CALL_DEPTH`); the ninth is refused at that call. The value itself reads only the
inputs (LANGUAGE_12 §9a), so declarations never form a cycle.

A result's kind decides where a call stands, before any Lua runs (LANGUAGE_12 §9a): a call to a
command that returns a value type is refused in text, "it stands in an option value". `returns:
visual` is read and completed, and each call is refused, "no Lua constructor builds a visual yet",
until Lua has visual constructors.

**Lua-valued options.** A command with a Lua body that `returns:` a number (`integer` a whole
one), length, percentage or angle stands in a field the graph reads, as a value function does:
`\\paginate(margin: \\inset(2))`, `width: \\column-width(cols)`, also as an operand. The graph build
runs no Lua: it binds the call in the calling source and reads its value from a results table its
caller passes (`litryn_publishing_build_values`), keyed by the command's library, its name and the
exact bound inputs; a call it finds no value for is a miss, which carries the bound call, and the
build goes on past a stand-in of the declared kind to meet every other, so a graph with a miss is
never ready. Every host builds a graph through one wrapper, `litryn_preview_graph`
(`cli/preview_policy.c`): trusted, it runs each miss once in a fresh environment of its declaring
file's root helpers and commands (`litryn_luajit_invoke` with the pre-bound call, under the
preview policy's limits) and builds again, until every call the build reaches has a value; a
document with no such call builds once. The same inputs give the same value (scripts are
deterministic), so the editor's session keeps the table across builds and revisions
(`litryn_preview_graph_results`, `live_session.c` `graph_with_results`): a prose or option edit,
or another capacity pass, reads a call it has run before instead of running it again, and only a
new call or new arguments run Lua. It is kept (when it holds a value) while the digest of the whole declarations holding
the Lua reached (bodies and signatures, the document's and its bank's) is unchanged and the
libraries the build used (qualifier, path, bytes) are those its values were run with; otherwise,
after a refusal or with a miss outstanding the session builds with a fresh table, so a kept value never decides what a cold build would not. The policy's
`lua_results_uncached` is the cache-off control; the CLI, proposals and cold compiles build with
a table of their own. Untrusted, no
Lua runs: the CLI refuses the call where it stands, problem 3198, until `--evaluate`; the editor's
preview composes with a stand-in of the declared kind (one, an inch, all of the basis, no turn) and
warning 4010 at the call, from a fresh table that keeps nothing, and outputs nothing until Trust
grants it (a stand-in graph that refuses for another reason reports 3198 instead). Lua's result is checked against `returns:`: a number is the nearest nine-digit
decimal (a whole one for `integer`), a length, percentage or angle its exact object; another kind
is problem 3037 at the call, and a script error or limit 3199. Arguments are computed before
layout, so they are numbers, lengths, angles, strings, booleans or choices, written out or naming
values no Lua computes (directly or through another value), with no em or percent; anything else,
or a command taking Content, a colour, a paint, an outline or a list, is problem 3197 at the
argument. A library's own value calling one is problem 3200 in the library, since a library's
graph is built with no document's trust. Pending: a Lua-valued call read after the graph, in a
Content option or a text command's argument (`\\note(size: \\inset(1))`), is refused there; results
of other kinds (`string`, `color`, …) in options; a cache across revisions keyed by the Lua bytes
reached (G7f).

Only a declaration standing directly at the root counts; inside prose or a group it stays an
ordinary generic call. A malformed declaration refuses the whole manifest with an origin and a
sentence naming what was expected. Commands, signature fields and bytes are bounded by explicit
limits. Command names use the fixed unqualified source spelling rules; input names use binding
rules. Qualified spellings are not command names: a library declares `note`, and its
documents' qualifier makes it `\house.note`.

**Queries.** `litryn_command_manifest_collect` publishes an owned result that survives source and
snapshot destruction; `litryn_command_manifest_json` writes the canonical schema that consumers
read: per command its `name`, `takes`, `returns` (`value` for a value function), `subject` and
`inputs`, each input with
`type`, `required`, `default` and `choices`. Operation 60 in
[EDITOR_APP](EDITOR_APP.md#application-protocol) returns it without trust. Editor Source
completion is the first consumer: command names, input names, choices and booleans, offered
before trust (see
[the walkthrough](EDITOR_QUICKSTART.md#declared-commands-and-source-completion)). Linking the
manifest requires no interpreter; `litryn_command_manifest_tests` builds without one.

## Bodies and helpers

`litryn_luajit_invoke` borrows one checked source/snapshot, the root `\lua` of helpers (or a
null site when the source has none), an ordinary invocation and the declarations collected from
that source, which it requires. It supplies an evaluation identity, finite runtime/Content
limits, a declaration count and native binding limits. No root scan, unselected body, recursive
computed property or automatic expansion occurs.

The helpers run first, with no arguments and exactly zero results; their globals stay for the
call. A document has at most one root `\lua`, and it holds shared helper functions only. Then
the invocation binds against its declaration's signature, and only then does that one body
load and run. Each body is its own chunk: it sees the helpers' globals, not their locals.

A length, percentage or angle input arrives as an exact quantity object, a number or integer as a
Lua number (binary64, exact to 2^53), a string or symbol as a string, content as Content and a list
as a table of its items, each as a lone input of its kind would. A colour, paint or outline arrives
as a read-only object holding the caller's name for it (or its RGB colour): `doc.color`,
`doc.format`'s `color` and a table's paints take it, never qualified as a library's own name even
when the library's Lua passes it on beside a name of the same spelling, and `doc.show` writes its
name. Two such objects are equal when they are of one kind and spelled alike. The body
loads behind a preamble naming the signature's fields as locals, on the body's first
line so Lua's line numbers stay the body's: `local body, kind, level = ...;`. Code that is one
Lua expression returns it, as the Lua prompt does (the chunk is first tried as `return` plus the
body); otherwise it is statements that use `return`. Exactly one result is required: native
Content, or a Lua string, which becomes plain text and is never read as markup.

| Misuse | Outcome |
| --- | --- |
| A helper chunk that returns a value | `COMMAND_SETUP_ARITY` |
| A call the declarations do not name | `COMMAND_UNKNOWN_NAME` |
| A call that does not match its signature | `COMMAND_BINDING`, before the body runs |
| A body that does not compile | `COMPILE_ERROR`, located on the body's line |
| A result that is neither Content nor a string | `COMMAND_RETURN_TYPE` |
| No result, or more than one | `RESULT_ARITY` |

`doc` is the fixed native constructor namespace, not reentrant dispatch. A body
cannot call another declared command.

Document evaluation reads the declarations first and refuses an invalid one before any Lua
runs, located at the declaration.

## Provenance, lifetimes and realization

```text
immutable source + authored snapshot (borrowed during operation)
  -> command result: owned Content, registration names/routes, bound fields
       VM and registry die
  + explicitly paired live Content bindings
  -> realization: owned text, typography, occurrences and copied call descriptor
       command result, graph, source and snapshot may die
  -> typesetting borrows realization; destroy typesetting first
```

The graph descriptor records setup-site provenance separately from invocation whole,
name and header origins and the selected registration ordinal. Node construction ordinals
distinguish setup and callback fragments.
Names and metadata are copied, not Lua strings or registry indexes. There is no invented
Lua definition-column or direct edit map from generated Text back to a String option.
All bound fields, including unused/defaulted/absent fields, are declared dependencies;
this is not instruction-level read tracking. SourceId/version claims remain caller
associations, not content hashes or permission to dereference destroyed snapshots.

## Work and refusal

Helpers and the body share the same instruction, native-operation, VM and Content budgets.
Registry and name inspection uses positive native visits/bytes limits. Registry capacity
includes names and old/new growth overlap, with publication checked against live registry
capacity.
The owned binding operation has its own peak-storage/visit/byte/depth accounting
under the supplied native limits. Payload/output/diagnostic and realization budgets
remain separate; graph construction never promises bounded occurrence expansion.

Signatures sort/index names once with iterative, allocation-free heapsort (O(F log F)); binding uses indexed name lookup and
selected expression traversal. The small operation-local registry performs charged linear
lookup for the called name, bounded by its explicit visit allowance. It never depends on unrelated document siblings. No
wall-clock or hostile-process isolation guarantee is made.

Outcomes distinguish helper compile/runtime/return count, unknown name, source binding, body
compile/runtime/return count/type and resource refusal. A binding refusal occurs before the
body runs (`callback_executions` stays zero) and carries a diagnostic naming the field, its
expected kind and any choices. Quantity and Content causes
retain their existing structured outcomes. Phase distinguishes setup and callback
Lua failures; available Lua line metadata refers to the real chunk, helpers or body. Operational
allocation/query/association failure is sticky and publishes nothing. Semantic refusal
has diagnostics/metadata but no usable Content or partially bound input table.

Automatic evaluation on open, persistent registries, per-call caching, registered-to-registered
dispatch and automatic properties are absent. Forwarded editing is [its own
contract](FORWARD_EDITING.md).

## Library commands

A [library](LANGUAGE.md#project-local-libraries) declares commands exactly as a document does,
with its own helpers. A call
`\house.note(kind: "x"){Body}` routes on its first segment to the library declared `house`
and nowhere else: an unqualified call never reaches a library, and a qualified one never
reaches the document's registry. Binding reads the invocation and its Content inputs from the
document's source; helpers, signatures and bodies come from the library's own bytes, so the
call's generator carries the library's identity and its setup origins are never reported as
document offsets (`litryn_document_report.library` names the owner of a refusal). Each call runs
one fresh VM holding the library's helpers. Preparation is lazy per library, on its first reached
call, so a library whose commands are unused neither runs nor pays.

Lua in a library names its own styles: `style = 'body'` means this library's `body` under
whatever qualifier the document chose. Document Lua spells `style = 'house.body'`. Declared
library commands appear in operation 60 as `house.note`, for completion with nothing executed.

## Explicit document coordinator

[Document evaluation](DOCUMENT_EVALUATION.md) discovers the root setup and reached
source calls, reusing this binder and selected-call machinery. The registry and binding
have independent private limits. Preparation retains what setup bound; each isolated replay
compares it before binding. The binder still neither
executes nested Content nor consults the surrounding receiving style. Field ordinals
remain local to the producing call, and the document assembly owns their namespaces.

Read-only binding association queries return copied SourceId/revision/length, selected
invocation and caller identity/version. The [evaluated inspector](EVALUATED_PREVIEW.md)
checks these facts against its completed call descriptors before copying typed inputs.
This retains no source or snapshot and grants no editing permission.
