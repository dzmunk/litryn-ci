# Bounded flow regression inputs

These three inputs are frozen reconstructions. The original reviewer's report, single-paragraph and automatic-hyphenation
bytes have not been recovered. They are specific sources/settings, not universal
character or page limits. `tests/flow_capacity.mjs` pins their hashes and checks
sizing and final composition separately.

All three compose under their original settings, as does the recovered unequal-frame
witness `examples/publishing-stories.litryn`. The test also requires their painted
bytes to equal the complete reference search, and a hostile derivation to compose the
same on every run.

All three put their text in one `\paginate(id,width:6in,height:9in){...}`: the source's
unchanged settings stay on `\document`, the text between the braces is byte for byte the
former root text, and the page is the geometry it composed with. The report and the long
paragraph write `hyphenate: false`, the setting they composed with. Each composes to a PDF
byte-identical to its previous spelling, and the pinned hashes moved only with those
respellings.

The recovered unequal-frame witness dropped its `line-breaking:optimized` field when that
field, whose only admitted value offered no choice, was removed. Composition settings are
otherwise unchanged.
