# Native browser input transport

The editor translates browser input intentions into native semantic actions.
JavaScript never computes visual-edit source patches. [EDITOR_APP](EDITOR_APP.md)
owns the application protocol and shared source/history coordinator;
[FORWARD_EDITING](FORWARD_EDITING.md) owns current native editing authority.
[WHITESPACE](WHITESPACE.md) specifies normalization and source-safe spelling.

## Selection and geometry

The current native inspection reader supplies hit targets, selection endpoints,
word boundaries and caret geometry. Page/body translation occurs once. Browser
text ranges, glyph-width guesses and nominal line heights do not supply editing
coordinates. For a click on blank paper, the native reader proposes the closest region,
preferring a containing frame column and then vertical/horizontal distance. It
includes read-only regions and refuses equal-distance competing owners. The complete
region union and native caret query must still admit the proposed point. This also
makes an empty frame reachable away from its first blank-line cell. Source Reveal
continues to require exact endpoints; it does not use proximity.
A painted page alone grants no permission: the active document,
source revision, publication and native target must agree.

`visual_input.ts` owns browser event translation and accepted continuations.
`publication_controller.ts` owns adoption and retirement. New candidates stay
noninteractive until successful adoption; obsolete readers cannot revive a
selection. The source CodeMirror adapter separately owns revision-bound source
input and projection. Both routes use one native Source and journal.

## Gestures and commitment

Supported typing, deletion, paragraph/line operations, formatting, navigation and
clipboard gestures use the current native capability. Refusals are explicit and
leave source/history unchanged. Generated output has no invented inverse edit;
forwarded input requires current unique ownership proof. DIRECT_STORY operations
require the application's explicit capability and a supported source owner.

A source barrier orders prior source input before a visual intention is admitted.
Accepted visual continuations retain their proven owner/selection relationship;
they cannot silently retarget a replacement publication. Layout or admission
failure must not discard committed source. Exact lost-response replay reuses the
same identity and payload, never a second edit. [EDITOR_APP](EDITOR_APP.md) and
[EDITING_CONTRACT](EDITING_CONTRACT.md) define the native refusal boundaries.

Empty paragraphs, blank markers and hard breaks use native inspection cells and
stops. Native story editing retains the final blank marker when directional deletion
would leave no surviving Paragraph; this is a checked source no-op. Successful
no-op replies retain the accepted continuation and return focus only after the
preview releases its in-flight controller. Queued deletions and text then use the
same current native caret. A deletion pressed or queued before a page's transformed frames are
placed waits in the continuation for that page to be ready
([EDITOR_APP](EDITOR_APP.md)); a key nothing can take is refused visibly, never dropped. Navigation changes selection without editing source. Enter submits a
paragraph intention; Shift-Enter currently refuses. Plain multiline paste normalizes
CR/CRLF to LF and uses the checked literal planner, spelling breaks as `\newline`.
Pasted command-looking bytes remain literal; unsupported cross-owner joins refuse.
A trusted paste into the focused pending-input sink can join an already accepted
visual continuation. It is bounded before normalization and retains a separate
literal-command boundary; it does not acquire authority from stale paint. Dispatch
waits for the continuation's same-document exact relocated native caret. Invalid
payloads, changed document/focus and composition refuse and retain earlier accepted
unsent input for recovery. Cut, Copy and drop still interrupt a pending continuation;
preedit is never turned into a paste. Only the source planner chooses separators, line endings and required escaping. Whitespace and command boundaries are checked
against the complete proposed transaction before commitment.

## Composition and platform input

Preedit is transient. The input sink is not a source mirror, and its text or a
composition-end event alone grants no commitment authority. Composition captures
one publication-bound selection; stale, cancelled or unsupported sequences refuse.
Settings and other incompatible actions preserve the existing explicit refusal
while composition or a visual continuation owns the input transition.

The native EditContext and textarea adapters follow the event contracts in
[FORWARD_EDITING](FORWARD_EDITING.md#native-word-and-committed-input-adapter).
They use native caret geometry to position platform input. Browser-specific event
sequences require their own qualification; ordinary simulated composition is not
proof of desktop IME behavior.

Desktop IME tests require fresh operator consent and must never be enabled by
ordinary acceptance. Neither ordinary browser tests nor launch tooling may change
keyboard/IBus state. See [VALIDATION](VALIDATION.md) for executable gates and manual
platform qualifications.
