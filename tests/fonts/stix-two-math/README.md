# STIX Two Math, the release's maths font

Unmodified STIX Two Math regular (CFF, with an OpenType MATH table) from
[STIX Fonts](https://github.com/stipub/stixfonts), tag `v2.13`, revision
`37308d44583ef882dc8b544aaa2e80ac8c406ebf`. The retained OFL.txt is the upstream SIL Open
Font License 1.1 notice; manifest.json records the original paths and byte hashes, which
`tools/validate.py modules` checks.

This is the face `\( … \)` and `\equation` are set in when no `math-font` names another
(LANGUAGE_12 §7, STATUS "Maths"): its MATH constants, italic corrections, accent attachments
and glyph variants drive maths layout, and its glyphs are painted and embedded as any face's.
It is never a text family and never named by a document. "STIX" is a trademark of the IEEE and
STIX Fonts a Reserved Font Name: the font is distributed only unmodified, as these bytes.
Builds never download fonts.
