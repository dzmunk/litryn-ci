# Optional editor frontend dependencies

Bootstrap explicitly with `npm ci --ignore-scripts` in this directory. Normal
launch and CMake never install packages or access a CDN. `package-lock.json` pins
the complete npm graph with registry integrity hashes; no install scripts run.

CodeMirror 6 provides state/view, explicit editing commands, search and language
support. No `basicSetup`, `history()` or `historyKeymap` is installed. Its official
[system guide](https://codemirror.net/docs/guide/) defines UTF-16 positions and
separate extensions; the native projection/history own Litryn semantics.
The source composition path is tested separately from the visual adapter. In the
pinned view 6.43.14, `DOMObserver` enables its existing EditContext manager only on
Android. Desktop Chrome contenteditable reproduced the unsupported untrusted end
sequence, with no native source/history change. `codemirror-context.mjs` applies
one build-only conditional change: explicit `EditorView.EDIT_CONTEXT === true`
also enables that existing manager. Its complete upstream `dist/index.js` SHA-256
is checked before replacement; node_modules remains byte-identical. The private
opt-in is version-bound, not an upstream stable API or user-agent override.
Firefox still uses CodeMirror's contenteditable transport.

The [upstream input implementation](https://github.com/codemirror/view/blob/main/src/input.ts)
and [EditContext discussion](https://discuss.codemirror.net/t/experimental-support-for-editcontext/8144)
explain why widget composition handling is not itself native commit permission.
Litryn separately buffers ChangeSets until a trusted tested terminal sequence;
upstream timers/DOM heuristics cannot authorize a source commit. The normal OS
Chrome/Firefox application lanes cover commit, cancellation and continued typing
in source and native panes; wider lifecycle/sequence acceptance remains required.

The application uses exact pinned esbuild and TypeScript versions for local
bundling/type checking. They are build dependencies, never engine dependencies.
All CodeMirror packages use MIT licenses distributed in their package LICENSE
files; esbuild uses MIT and TypeScript Apache-2.0. The build retains bundled legal
comments. The build copies all installed dependency licenses into `LICENSES.txt`, emits a
version/integrity/license-hash manifest, and refuses missing licenses or a
lockfile/version mismatch. Both files are locally served from hash-bound assets.

The interface's icons and faces are vendored rather than installed: unmodified files of three
npm release archives, each in `dependencies/` with a manifest of the archive's integrity and every
retained file's SHA-256, `LITRYN_VENDORED.json` (not a `*MANIFEST*` name: the interface's files are
not inputs of the native layout identity, which hashes dependency manifests) ([Lucide](../../dependencies/lucide/LITRYN.md) 1.73.0, ISC;
[Inter](../../dependencies/inter/LITRYN.md) and
[JetBrains Mono](../../dependencies/jetbrains-mono/LITRYN.md) from Fontsource 5.3.0, OFL-1.1,
Latin subsets). `vendored.mjs` checks them at build; `tools/validate.py modules` checks them too.
The build credits them in `LICENSES.txt` and `dependencies.json` and copies the faces beside
`style.css`, served under `font-src 'self'`. The icons reach the app through the generated
`src/ui/kit/icon_data.ts` (`node tools/editor_icons.mjs --write`).
