# Pinned private utf8proc dependency

Unmodified released utf8proc 2.12.0, tag `v2.12.0`, commit
`79cdd5ab40c79afa559f689ffc13b76812dee1ac`, Unicode 18.0.0.
[License and Unicode notices](LICENSE.md) and exact
[manifest](../../tests/unicode/manifest.json) accompany the source.

`litryn_editing`, optional `litryn_typesetting` and `litryn_line_discretionary` share the production static
target independently. `litryn_core` does not depend on it. Native and Wasm use the same pin with no system lookup/download or fallback.
The optional allocation-trap conformance target compiles this same source separately;
trap definitions never apply to production. The official test data stays under
`tests/unicode/data` and is not shipped in the editor.

Segmentation calls the stateful scalar-pair API, not allocating normalization APIs.
The editing adapter decodes Litryn source spans directly without changing document encoding
or ownership. Typesetting decodes itemization-owned logical UTF-8 instead; it never
reads source or calls editing. Discretionary shaping segments its owned transformed
display UTF-8 without changing logical itemization. Preserve upstream files byte-for-byte. Upgrade rules/data/tests and
notices together as specified in [EDITING](../../docs/EDITING.md#unicode-boundaries).
