# Inter (the editor's interface face)

Unmodified WOFF2 files of Inter, weights 400, 500 and 600, Latin subset, as `@fontsource/inter`
5.3.0 publishes them in its npm release archive
<https://registry.npmjs.org/@fontsource/inter/-/inter-5.3.0.tgz> (integrity and SHA-256 in
[the manifest](LITRYN_VENDORED.json)). Inter is by The Inter Project Authors
(<https://github.com/rsms/inter>) under the [SIL Open Font License 1.1](LICENSE).

Fontsource's Latin subsets are retained rather than the full faces of Inter's own release: they
are a sixth of the size, and the editor's stylesheet declares their `unicode-range`, so text
outside it falls back to the system interface face. The editor build copies these files beside
`style.css` and serves them under `font-src 'self'`; `apps/editor/build.mjs` and
`tools/validate.py modules` refuse bytes that differ from the manifest.
