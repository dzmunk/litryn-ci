# Editor recovery

## Current-source read-only presentation

The canonical EditorView constructor has a separate recovery item stream for a
rejected ordinary Paragraph containing
an issue-bearing Strong or Emphasis. It works on first load, without a
previous snapshot. The strict editing profile remains the capability authority.

The owner stays `UNSUPPORTED`, with its profile reason, no writable runs and no
empty insertion target. Typed recovery items are Text, source island, source gap,
or synthetic diagnostic. They borrow result-local owner handles and retain exact
current SourceId/revision/length associations. Inspection exposes owner and opener
ranges and the actual issue's separate location. Synthetic label characters have
no source-text positions. Gap ranges are source-derived, not new authored origins.

Only defined prose child edges and
the attached Content Body of an exact unconfigured core Style within that owner
are traversed. Style eligibility and projection use the same body-edge check:
exact semantic core identity, one Body entry targeting Content, and no local
Style issue. Descendant issues do not disqualify this edge. Empty `()` and accepted
header trivia are allowed; configured, qualified and unknown invocations remain
opaque source islands. Standalone Style recovery is not supported. Argument/value
entries are never prose, and properties are neither interpreted nor evaluated.
All formatting effects in the read-only owner are suppressed, including complete
nested formatting; its text
still appears once in source order. Local errors emit labels such as
`[unclosed \strong]` only when the current CST establishes a direct zero-width
Missing `}` child of that exact wrapper at the issue location. Construction
seeks the wrapper's source envelope and inspects direct children, skipping
unrelated owners and nested subtrees; inspected records are measured. It copies
the classification into the view, never a CST pointer. Generic Missing codes,
incomplete flags and opener presence alone are insufficient. Missing header
separators and other header defects use `[invalid \strong]` (likewise Emphasis), even if another diagnostic marks the wrapper incomplete. Missing
Content in a bare core form is reported against its wrapper with the actual
zero-width issue location, not as source text or an invented closer. Descendant
issues do not manufacture ancestor errors: a closed wrapper with an invalid
block child receives no missing-closer label.

Unknown invocations and Lua are
source islands bounded by canonical envelopes, not recursively interpreted prose.
Comments and source-only gaps remain source representations. Physical newline
bytes in Text/gaps stay visible without creating semantic Paragraphs or hard breaks.
An opaque envelope and its descendants are never displayed twice. Traversal is
depth-bounded; deep unsupported material stays a source island. Configured explicit
Paragraphs and unrelated unsupported owner families retain placeholder behavior.

`Hello \strong{world` shows `Hello [unclosed \strong]world` without changing source,
ownership, or the zero-width Missing fact. A nested `\blankline` remains a misplaced descendant. Closing Strong before a blank line and
closing it only at EOF produce different canonical trees and recovery displays.

Copying preserves arbitrary source bytes, including invalid UTF-8 and NUL. Wasm
uses replacement decoding and a visible NUL symbol; HTML/SVG use escaped scalar
references with invalid/control-byte display replacement. These display policies
never repair source or define carets. Hosts never inject authored strings as HTML.
Browser click/keyboard inspection clears the engine edit selection and reports
source/issue locations, without snapping to a neighbor. C rejects insert/delete/
ParagraphBreak against these unsupported blocks. Supported siblings stay editable.

Recovery views use canonical flat storage. Persistent preparation reports
`NOT_PREPARED / RECOVERY` and leaves the usable flat view intact. No recovery
certificate is added; existing valid-owner locality proofs are unchanged.
Publication is staged and source-authoritative, including allocation failures and
post-commit canonical rebuilding. Source repair reconstructs the current view,
never reusing old markers or targets. Source/CST are borrowed only for construction;
the authored result remains borrowed through view destruction.
