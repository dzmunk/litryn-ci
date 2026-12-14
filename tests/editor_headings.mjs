import assert from 'node:assert/strict';
import {
    headingStepChanges,
    elementStyleChanges,
    objectStyleChanges,
    listNumberingChanges,
    listMarkerChanges,
    enclosingHeader,
} from '../apps/editor/src/edits/heading_source.ts';
import { emptyKind } from '../apps/editor/src/edits/vocabulary_source.ts';
import { say } from '../apps/editor/src/messages/say.ts';
const apply = (text, changes) =>
    changes
        .slice()
        .reverse()
        .reduce((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), text);

// Text becomes a heading natively (EDITING "Paragraph kinds"); a caret on an empty line or in an
// empty paragraph makes it an empty heading with the caret in it, level 1 not written.
const empty = (text, kind, level) => {
    const at = text.indexOf('|');
    const source = text.replace('|', '');
    const made = emptyKind(source, at, at, kind, level);
    if (!made) return null;
    const after = apply(source, made.changes);
    return `${after.slice(0, made.caret)}|${after.slice(made.caret)}`;
};
const heading = (text, level) => empty(text, 'heading', level);
assert.equal(heading('Lead.\n\n|\nBody.', 2), 'Lead.\n\n\\heading(level: 2){|}\nBody.');
assert.equal(heading('|', 1), '\\heading{|}');
assert.equal(heading('a\n\n\\bl|ankline\n\nb', 1), 'a\n\n\\heading{|}\n\nb');
// An empty heading takes another level, its other options kept, or becomes another kind.
assert.equal(heading('\\heading{|}', 3), '\\heading(level: 3){|}');
assert.equal(
    heading('a\n\\heading(level: 2, style: aside){|}\nb', 1),
    'a\n\\heading(style: aside){|}\nb',
);
assert.equal(heading('\\heading(level: 2){|}', 2), '\\heading(level: 2){|}');
assert.equal(empty('a\n\\heading(level: 2){ |}', 'quote'), 'a\n\\quote{|}');
assert.equal(heading('\\quote{|}\n\nb', 1), '\\heading{|}\n\nb');
// Text, or a selected range, is the native command's.
assert.equal(heading('Body|', 3), null);
assert.equal(heading('\\heading{a|}', 3), null);
assert.equal(emptyKind('\n\n', 0, 1, 'heading', 1), null);
assert.equal(
    enclosingHeader('\\list{\\item{a \\strong{b} c}}', 22, ['list']),
    0,
    "the list round an item's text, past a format",
);
assert.equal(enclosingHeader('\\list{x} y', 10, ['list']), -1, 'none after its body');
console.log(
    'PASS an empty heading with the caret in it on an empty line, in an empty paragraph or in an empty block',
);

// A heading's own style: set, replace or clear `style:` in the header at the caret, one change.
for (const [text, style, expected] of [
    ['\\heading(level: 2){T}', 'appendix', '\\heading(level: 2, style: appendix){T}'],
    ['\\heading{T}', 'appendix', '\\heading(style: appendix){T}'],
    ['\\heading{T}', 'a', '\\heading(style: a){T}'],
    [
        '\\heading(level: 2, style: old){T}',
        'house.lead',
        '\\heading(level: 2, style: house.lead){T}',
    ],
    ['\\heading(level: 2, style: old){T}', '', '\\heading(level: 2){T}'],
    ['\\heading(style: old, level: 2){T}', '', '\\heading(level: 2){T}'],
    ['\\heading(style: old){T}', '', '\\heading{T}'],
    ['x\n  \\heading(level: 1){T}\ny', 's', 'x\n  \\heading(level: 1, style: s){T}\ny'],
]) {
    const at = text.indexOf('\\heading') + 3;
    assert.equal(apply(text, elementStyleChanges(text, at, at, style)), expected);
}
for (const [text, at] of [
    ['\\heading(level: 2){T}', 19],
    ['plain', 2],
    ['\\heading(alt: "x"){T}', 3],
    ['\\heading(level: 2) -- note\n{T}', 3],
    ['\\listing{T}', 3],
])
    assert.throws(() => elementStyleChanges(text, at, at, 's'));
assert.throws(() => elementStyleChanges('\\heading{T}', 3, 3, '#1'));
console.log("PASS a heading's own style set, replaced and cleared at the header caret");

// A list's and an item's own style, at the caret in its header; the innermost header holding it.
for (const [text, find, style, expected] of [
    ['\\list(kind: numbered){', '\\list', 'steps', '\\list(kind: numbered, style: steps){'],
    ['\\list{\\item{a}}', '\\list', 'steps', '\\list(style: steps){\\item{a}}'],
    ['\\list{\\item{a}}', '\\item', 'lead', '\\list{\\item(style: lead){a}}'],
    ['\\list(style: steps){', '\\list', '', '\\list{'],
    // A figure's (LANGUAGE §6): its counter options before its kind's `for:` style.
    ['\\figure{\\image("a.png")}', '\\figure', 'chart', '\\figure(style: chart){\\image("a.png")}'],
    ['\\figure(kind: plate, style: old){\\a}', '\\figure', '', '\\figure(kind: plate){\\a}'],
]) {
    const at = text.indexOf(find) + 2;
    assert.equal(apply(text, elementStyleChanges(text, at, at, style)), expected);
}
console.log("PASS a list's, an item's and a figure's own style at the header caret");

// An object's own style, in its call's options however they are written.
for (const [text, style, expected] of [
    ['\\rectangle(x: 1in, y: 1in)', 'boxed', '\\rectangle(x: 1in, y: 1in, style: boxed)'],
    [
        '\\frame(note, x: 1in,\n  stroke: (paint: ink, width: 1pt)){T}',
        'boxed',
        '\\frame(note, x: 1in,\n  stroke: (paint: ink, width: 1pt), style: boxed){T}',
    ],
    ['\\group(style: old, opacity: 50%){\\a}', '', '\\group(opacity: 50%){\\a}'],
    [
        '\\group(opacity: 50%,\n  style: old){\\a}',
        'lifted',
        '\\group(opacity: 50%,\n  style: lifted){\\a}',
    ],
    ['\\group{\\a}', 'lifted', '\\group(style: lifted){\\a}'],
    ['\\image("a(1).png", width: 1in)', 'x', '\\image("a(1).png", width: 1in, style: x)'],
    // An artwork's use, bare and beside its inputs.
    ['\\badge', 'clear', '\\badge(style: clear)'],
    [
        '\\badge(x: 1in, c: (r: 1, g: 2, b: 3))',
        'clear',
        '\\badge(x: 1in, c: (r: 1, g: 2, b: 3), style: clear)',
    ],
])
    assert.equal(apply(text, objectStyleChanges(text, 0, style)), expected);
assert.throws(() => objectStyleChanges('\\group(opacity: 50% -- half\n){\\a}', 0, 's'));
// A style's name follows the name rule (LANGUAGE §12, "Tokens"): `_` is no name character.
for (const style of ['my_box', '_box', 'box-', '#1'])
    assert.throws(() => objectStyleChanges('\\rectangle(x: 1in)', 0, style));
assert.equal(
    apply('\\rectangle(x: 1in)', objectStyleChanges('\\rectangle(x: 1in)', 0, 'house.box-2')),
    '\\rectangle(x: 1in, style: house.box-2)',
);
console.log("PASS an object's own style in its call's options");

// A list's own numbering at the caret in its header: a style's name or a format string.
for (const [text, numbering, expected] of [
    ['\\list(kind: numbered){', 'roman', '\\list(kind: numbered, numbering: roman){'],
    ['\\list(kind: numbered){', '({n})', '\\list(kind: numbered, numbering: "({n})"){'],
    [
        '\\list(kind: numbered, numbering: "({n})"){',
        'alpha',
        '\\list(kind: numbered, numbering: alpha){',
    ],
    ['\\list(kind: numbered, numbering: roman){', '', '\\list(kind: numbered){'],
])
    assert.equal(apply(text, listNumberingChanges(text, 2, 2, numbering)), expected);
assert.throws(() => listNumberingChanges('\\list(kind: numbered){', 2, 2, 'no placeholder'));
// A bulleted list has no numbers to style (LANGUAGE "Lists"), nor a numbered one a marker.
assert.throws(() => listNumberingChanges('\\list{', 2, 2, 'roman'));
assert.throws(() => listMarkerChanges('\\list(kind: numbered){', 2, 2, 'marker', '–'));
assert.throws(() => listNumberingChanges('\\heading{T}', 2, 2, 'roman'));
console.log("PASS a list's own numbering at the header caret");

// A bulleted list's own marker and marker gap.
assert.equal(
    apply('\\list{', listMarkerChanges('\\list{', 2, 2, 'marker', '–')),
    '\\list(marker: "–"){',
);
assert.equal(
    apply(
        '\\list(marker: "–"){',
        listMarkerChanges('\\list(marker: "–"){', 2, 2, 'marker-gap', '4'),
    ),
    '\\list(marker: "–", marker-gap: 4pt){',
);
assert.equal(
    apply('\\list(marker: "–"){', listMarkerChanges('\\list(marker: "–"){', 2, 2, 'marker', '')),
    '\\list{',
);
assert.throws(() => listMarkerChanges('\\list{', 2, 2, 'marker-gap', '-1'));
assert.throws(() => listMarkerChanges('\\list{', 2, 2, 'marker-gap', '1mm'));
assert.equal(
    apply('\\list{', listMarkerChanges('\\list{', 2, 2, 'marker-gap', '0.5 em')),
    '\\list(marker-gap: 0.5em){',
);
console.log("PASS a list's own marker and marker gap at the header caret");

// Promote and Demote step the heading's level by one, at the caret in its text or header; level 1
// is unwritten, and the ends, a level that is not a number and a caret off a heading refuse.
const step = (text, at, by) => apply(text, headingStepChanges(text, at, at, by));
assert.equal(step('\\heading{Title}', 10, 1), '\\heading(level: 2){Title}');
assert.equal(step('\\heading(level: 2){Title}', 22, -1), '\\heading{Title}');
assert.equal(
    step('Body.\n\\heading(method, level: 3){Title}\n', 33, 1),
    'Body.\n\\heading(method, level: 4){Title}\n',
);
assert.equal(step('\\heading(level: 5, style: a){T}', 2, -1), '\\heading(level: 4, style: a){T}');
for (const [text, by, id] of [
    ['\\heading{T}', -1, 'edits.heading-top'],
    ['\\heading(level: 6){T}', 1, 'edits.heading-bottom'],
    ['\\heading(level: deep){T}', 1, 'edits.heading-level'],
    ['Plain text.', 1, 'edits.heading-caret'],
])
    assert.throws(() => headingStepChanges(text, text.length - 2, text.length - 2, by), {
        message: say(id),
    });
console.log('PASS Promote and Demote step a heading by one level, within 1 to 6');
