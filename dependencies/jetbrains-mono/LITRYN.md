# JetBrains Mono (the editor's source face)

Unmodified WOFF2 files of JetBrains Mono, weights 400 and 500, Latin subset, as
`@fontsource/jetbrains-mono` 5.3.0 publishes them in its npm release archive
<https://registry.npmjs.org/@fontsource/jetbrains-mono/-/jetbrains-mono-5.3.0.tgz> (integrity and
SHA-256 in [the manifest](LITRYN_VENDORED.json)). JetBrains Mono is by The JetBrains Mono
Project Authors (<https://github.com/JetBrains/JetBrainsMono>) under the
[SIL Open Font License 1.1](LICENSE).

Fontsource's Latin subsets are retained for their size; the editor's stylesheet declares their
`unicode-range`, so source text outside it falls back to the system monospace face. The editor
build copies these files beside `style.css` and serves them under `font-src 'self'`;
`apps/editor/build.mjs` and `tools/validate.py modules` refuse bytes that differ from the manifest.
