# Bounded flow regression inputs

These three inputs are frozen reconstructions. The original reviewer's report, single-paragraph and automatic-hyphenation
bytes have not been recovered. They are specific sources/settings, not universal
character or page limits. `tests/flow_capacity.mjs` pins their hashes and checks
sizing and final composition separately under the unchanged native allowances.

All three compose under their original settings, as does the recovered unequal-frame
witness `examples/publishing-stories.litryn`. The test also requires their painted
bytes to equal the complete reference search run without allowance, and hostile
derivations of two of them to keep exhausting the edge allowance.

All three put their text in one `\paginate(id){...}` with no page field: the source's
unchanged settings stay on `\document`, the text between the braces is byte for byte the
former root text, and the language's page defaults are the geometry it composed with
before. Each composes to a PDF byte-identical to its previous spelling, its search floors
did not move, and the pinned hashes moved only with those respellings.

The recovered unequal-frame witness dropped its `line-breaking:optimized` field when that
field, whose only admitted value offered no choice, was removed. Composition settings are
otherwise unchanged and its pinned search floors did not move.
