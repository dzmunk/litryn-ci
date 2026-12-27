import assert from 'node:assert/strict';
import {
    endnoteChanges,
    endnotesChanges,
    footnoteChanges,
    emptyKind,
    tabChanges,
    atomSource,
    tableChanges,
    cellRotationChanges,
    contentsChanges,
    discretionaryHyphenChanges,
} from '../apps/editor/src/edits/vocabulary_source.ts';
import { linkChanges } from '../apps/editor/src/edits/link_source.ts';
import { titleChanges } from '../apps/editor/src/edits/title_source.ts';
import {
    figureChanges,
    artworkFigureChanges,
    artworkNames,
    imageFiles,
    inlineArtworkChanges,
    inlineShapeChanges,
    inlineImageChanges,
} from '../apps/editor/src/edits/picture_source.ts';
import { breakChanges } from '../apps/editor/src/edits/break_source.ts';
import {
    referenceChanges,
    referenceTargets,
    targetReferenceChanges,
} from '../apps/editor/src/edits/references.ts';
const apply = (text, changes) =>
    changes
        .slice()
        .reverse()
        .reduce((s, c) => s.slice(0, c.from) + c.insert + s.slice(c.to), text);

// Text becomes a list or a quote natively (EDITING "Paragraph kinds"); a caret on an empty line,
// or an empty paragraph's marker, makes an empty one in its place, the caret in it.
const empty = (text, at, kind, level) => {
    const made = emptyKind(text, at, at, kind, level);
    if (!made) return null;
    const after = apply(text, made.changes);
    return `${after.slice(0, made.caret)}|${after.slice(made.caret)}`;
};
assert.equal(empty('', 0, 'list'), '\\list{\n  \\item{|}\n}');
assert.equal(empty('', 0, 'numbered-list'), '\\list(kind: numbered){\n  \\item{|}\n}');
// A file whose lines end CR LF gets its new lines ended so too.
assert.equal(empty('a\r\n\r\n', 3, 'list'), 'a\r\n\\list{\r\n  \\item{|}\r\n}\r\n');
assert.equal(empty('', 0, 'quote'), '\\quote{|}');
const blank = 'a\n\n\\blankline\n\nb';
const marker = blank.indexOf('\\blankline');
assert.equal(empty(blank, marker, 'list'), 'a\n\n\\list{\n  \\item{|}\n}\n\nb');
assert.equal(empty(blank, marker, 'quote'), 'a\n\n\\quote{|}\n\nb');
// A construct with nothing in it takes its kind natively, wherever its braces stand: at the end of
// its story's, in one line with them, or over lines. A text's own empty line is written here.
for (const [text, kind, made] of [
    ['a\n\n\\heading{|}}\n', 'heading', null],
    ['\\paginate(s){\\quote{|}}', 'list', null],
    ['\\heading(level: 2){\n|}\nb', 'quote', null],
    ['\\item(style: "a) \\"b"){\n  |\n}', 'heading', null],
    ['\\paginate(s){\n|\n}', 'heading', '\\paginate(s){\n\\heading{|}\n}'],
    ['\\frame(x: (0in + 1in)){\n|\n}', 'quote', '\\frame(x: (0in + 1in)){\n\\quote{|}\n}'],
]) {
    const at = text.indexOf('|');
    assert.equal(empty(text.replace('|', ''), at, kind), made);
}
assert.equal(emptyKind('a \\quote{} b', 9, 9, 'heading', 1), null);
assert.equal(emptyKind('One\nTwo', 1, 1, 'list'), null);
assert.equal(emptyKind('\n\n', 0, 2, 'quote'), null);

// A link wraps exactly its selection and quotes the address as a value.
const link = apply('See this page.', linkChanges('See this page.', 4, 13, 'https://a.b/"x"'));
assert.equal(link, 'See \\link("https://a.b/\\"x\\""){this page}.');
assert.equal(
    apply('See the map.', linkChanges('See the map.', 8, 11, 'map')),
    'See the \\link(map){map}.',
);
assert.throws(() => linkChanges('a\nb', 0, 3, 'u'));
assert.throws(() => linkChanges('abc', 0, 3, ''));

assert.equal(apply('See .', referenceChanges('See .', 4, 4, 'steps')), 'See \\ref(steps).');

// Contents and a list of tables are written in place of an empty line: they end the paragraph
// before them and start a new one after them (LANGUAGE §12 "Paragraphs"), so no blank line is
// written beside them, in the line endings the source uses.
assert.equal(apply('a\n\nb', contentsChanges('a\n\nb', 2, 2)), 'a\n\\contents(depth: 3)\nb');
assert.equal(
    apply('a\n\nb', contentsChanges('a\n\nb', 2, 2, 'tables')),
    'a\n\\contents(\\table)\nb',
);
// The caret in text, as the page's always is: the block follows its paragraph.
assert.equal(
    apply('text\n}', contentsChanges('text\n}', 1, 1, 'tables')),
    'text\n\\contents(\\table)\n}',
);
assert.equal(
    apply('a\n\nb', contentsChanges('a\n\nb', 2, 2, 'figures')),
    'a\n\\contents(\\figure)\nb',
);
// In the \block of a paragraph set before any text, it takes that text's place.
for (const [before, after] of [
    ['\\block(font-size: 18pt){', '}'],
    ['a\n\n\\block(color: (r: 1, g: 0, b: 0)){', '}\n\nb'],
])
    assert.equal(
        apply(before + after, contentsChanges(before + after, before.length, before.length)),
        `${before}\\contents(depth: 3)${after}`,
    );
for (const [doc, at, expected] of [
    ['a\n\n\n\nb', 3, 'a\n\n\\contents(depth: 3)\n\nb'],
    ['\\block{\n\n}', 8, '\\block{\n\\contents(depth: 3)\n}'],
    ['\\block{\n  \n  b}', 9, '\\block{\n\\contents(depth: 3)\n  b}'],
    ['a\r\n\r\nb', 3, 'a\r\n\\contents(depth: 3)\r\nb'],
    ['a\n', 2, 'a\n\\contents(depth: 3)'],
    ['\nb', 0, '\\contents(depth: 3)\nb'],
])
    assert.equal(apply(doc, contentsChanges(doc, at, at)), expected, JSON.stringify(doc));
assert.equal(
    apply('See page .', referenceChanges('See page .', 9, 9, 'steps', 'page')),
    'See page \\ref(steps, show: page).',
);
assert.throws(() => referenceChanges('See', 0, 3, 'x'));
// An atom's name ends by itself before a sentence's dot, other punctuation, a space, a line end, a
// closing brace or the end; `()` ends it only where what follows would continue it, make it
// qualified (a dot before a letter) or attach to it, and before a hyphen always, as typing after
// one could continue the name (LANGUAGE "Tokens").
assert.equal(apply('Name.', tabChanges('Name.', 4, 4)), 'Name\\tab.');
assert.equal(apply('Name. Next', tabChanges('Name. Next', 4, 4)), 'Name\\tab. Next');
assert.equal(apply('Name.x', tabChanges('Name.x', 4, 4)), 'Name\\tab().x');
assert.equal(apply('Name.5', tabChanges('Name.5', 4, 4)), 'Name\\tab.5');
assert.equal(apply('Name-', tabChanges('Name-', 4, 4)), 'Name\\tab()-');
assert.equal(apply('Name;', tabChanges('Name;', 4, 4)), 'Name\\tab;');
assert.equal(apply('Name price', tabChanges('Name price', 4, 4)), 'Name\\tab price');
assert.equal(apply('Name', tabChanges('Name', 4, 4)), 'Name\\tab');
assert.equal(apply('Name12', tabChanges('Name12', 4, 4)), 'Name\\tab()12');
assert.equal(apply('NameQ', tabChanges('NameQ', 4, 4)), 'Name\\tab()Q');
for (const [after, spelling] of [
    ['x', '\\tab()'],
    ['7', '\\tab()'],
    ['(', '\\tab()'],
    ['{', '\\tab()'],
    ['[', '\\tab()'],
    ['-x', '\\tab()'],
    ['.x', '\\tab()'],
    ['- x', '\\tab()'],
    ['-', '\\tab()'],
    ['.5', '\\tab'],
    ['. x', '\\tab'],
    ['.', '\\tab'],
    [' ', '\\tab'],
    ['\n', '\\tab'],
    ['}', '\\tab'],
    ['\\x', '\\tab'],
    [',', '\\tab'],
    ['', '\\tab'],
])
    assert.equal(atomSource('tab', after, 0), spelling, JSON.stringify(after));
assert.throws(() => tabChanges('Name', 0, 4));
// A table on an empty line: a header row of the given columns, then its body rows, a blank line
// between it and the paragraphs round it.
assert.equal(
    apply('A\n\n\nB', tableChanges('A\n\n\nB', 3, 3, '2 x 3')),
    'A\n\n\\table(header-rows: 1){\n  \\row{Heading | Heading}\n  \\row{Text | Text}\n' +
        '  \\row{Text | Text}\n}\n\nB',
);
assert.equal(apply('', tableChanges('', 0, 0, '1 x 1')), '\\table{\n  \\row{Text}\n}');
assert.equal(
    apply('a\r\n\r\nb', tableChanges('a\r\n\r\nb', 3, 3, '1x2')),
    'a\r\n\r\n\\table(header-rows: 1){\r\n  \\row{Heading}\r\n  \\row{Text}\r\n}\r\n\r\nb',
);
assert.equal(
    apply('Name\nmore\n\nnext', tableChanges('Name\nmore\n\nnext', 0, 0, '1 x 1')),
    'Name\nmore\n\n\\table{\n  \\row{Text}\n}\n\nnext',
);
assert.throws(() => tableChanges('', 0, 0, '0 x 3'));
assert.throws(() => tableChanges('', 0, 0, '21 x 3'));
assert.throws(() => tableChanges('', 0, 0, 'three'));
// Turn table cell: a bare cell is written \cell(rotation: …), a written one takes or loses it, a
// quarter turn leaves its row as it is (the row takes the turned text's height), and only a cell
// of a one-line row turns.
{
    const row = '  \\row{Time | Height | Note}\n';
    const at = (text, word) => text.indexOf(word) + 1;
    const turned = apply(
        row,
        cellRotationChanges(row, at(row, 'Height'), at(row, 'Height'), '180'),
    );
    assert.equal(turned, '  \\row{Time | \\cell(rotation: 180deg){Height} | Note}\n');
    const quarter = apply(
        turned,
        cellRotationChanges(turned, at(turned, 'Height'), at(turned, 'Height'), '90deg'),
    );
    assert.equal(quarter, '  \\row{Time | \\cell(rotation: 90deg){Height} | Note}\n');
    const upright = apply(
        quarter,
        cellRotationChanges(quarter, at(quarter, 'Height'), at(quarter, 'Height'), '0'),
    );
    assert.equal(upright, '  \\row{Time | \\cell{Height} | Note}\n');
    const kept = '\\row(fill: sand){\\cell(span: 2, fill: red){a \\| b} | c}';
    assert.equal(
        apply(kept, cellRotationChanges(kept, at(kept, 'a \\'), at(kept, 'a \\'), '270')),
        '\\row(fill: sand){\\cell(span: 2, fill: red, rotation: 270deg){a \\| b} | c}',
    );
    assert.throws(() => cellRotationChanges(row, 0, 0, '45'));
    assert.throws(() => cellRotationChanges('Plain text', 2, 2, '90'));
    assert.throws(() => cellRotationChanges(row, 0, row.length, '90'));
}
assert.equal(
    apply('Leaseholder', discretionaryHyphenChanges('Leaseholder', 5, 5)),
    'Lease\\-holder',
);
assert.throws(() => discretionaryHyphenChanges('a-b', 1, 1));
assert.throws(() => discretionaryHyphenChanges('ab', 0, 2));
assert.throws(() => referenceChanges('See', 0, 0, 'not an id'));

const figure = apply('Text', figureChanges('Text', 2, 2, 'images/river.png', 'fig-river'));
// Its picture and caption on lines of their own, two spaces deeper.
assert.equal(
    figure,
    'Text\n\n\\figure(fig-river){\n  \\group(width: 3in, height: 2in, fit: contain, alt: ""){\\image("images/river.png")}\n  \\caption{Caption}\n}',
);
const draft = '\\figure(river){\n  \\caption{Caption}\n}';
// Between a story's braces, and on the empty line of one that New opens.
for (const [open, close] of [
    ['\\paginate(text){', '}'],
    ['\\paginate(text){\n', '\n}\n'],
]) {
    const empty = open + close;
    assert.equal(
        apply(empty, figureChanges(empty, open.length, open.length, null, 'river')),
        `\\paginate(text){\n${draft}\n${close.trimStart()}`,
    );
}
assert.equal(
    apply('\r\n', figureChanges('\r\n', 0, 0, null, 'river')),
    draft.replaceAll('\n', '\r\n') + '\r\n',
);
assert.throws(() => figureChanges('', 0, 0, null, 'not an id'));
assert.throws(() => figureChanges('', 0, 0, '', 'x'));
assert.throws(() => figureChanges('', 0, 0, '../river.png', 'x'));
assert.throws(() => figureChanges('', 0, 0, 'river', 'x'));
// A figure showing an artwork: its use written directly, at its natural size, with a caption.
assert.equal(
    apply('Text', artworkFigureChanges('Text', 2, 2, 'buoy', 'fig-buoy')),
    'Text\n\n\\figure(fig-buoy){\n  \\buoy(alt: "")\n  \\caption{Caption}\n}',
);
assert.deepEqual(
    artworkNames('\\artwork(buoy){}\n\\artwork( can-2 , inputs: ()){}\\artwork(buoy){}'),
    ['buoy', 'can-2'],
);
assert.throws(() => artworkFigureChanges('', 0, 0, '', 'x'));
assert.throws(() => artworkFigureChanges('', 0, 0, 'buoy', 'not an id'));
// An artwork's use in its line at the caret, `()` ending its name before a letter, a hyphen, a dot
// or an opening bracket, nothing before a space.
assert.equal(
    apply('A mark here.', inlineArtworkChanges('A mark here.', 7, 7, 'buoy')),
    'A mark \\buoy()here.',
);
assert.equal(
    apply('A mark here.', inlineArtworkChanges('A mark here.', 6, 6, 'buoy')),
    'A mark\\buoy here.',
);
assert.equal(apply('A mark.', inlineArtworkChanges('A mark.', 6, 6, 'buoy')), 'A mark\\buoy.');
assert.equal(apply('A mark!', inlineArtworkChanges('A mark!', 6, 6, 'buoy')), 'A mark\\buoy!');
assert.throws(() => inlineArtworkChanges('A mark', 0, 2, 'buoy'));
assert.throws(() => inlineArtworkChanges('A mark', 1, 1, ''));
// A drawn shape in its line at the caret, painted so it shows; never over a selection.
assert.equal(
    apply('A mark here.', inlineShapeChanges('A mark here.', 7, 7)),
    'A mark \\rectangle(width: 3mm, height: 3mm, fill: black)here.',
);
assert.throws(() => inlineShapeChanges('A mark', 0, 2));
// An image in its line, at the caret, at its natural size.
assert.equal(
    apply('A mark here.', inlineImageChanges('A mark here.', 7, 7, 'images/star.png')),
    'A mark \\image("images/star.png")here.',
);
assert.throws(() => inlineImageChanges('A mark', 0, 2, 'images/star.png'));
assert.throws(() => inlineImageChanges('A mark', 1, 1, '../star.png'));
// The files the source's images name, each once, the first written first.
assert.deepEqual(
    imageFiles(
        '\\image("b.png",x:0in,y:0in,width:1in)\n\\figure{\\image( "a/r.png", width: 1in)}\n' +
            '\\image("b.png",x:1in,y:0in,width:1in)\\image("../x.png")\\resource(id: r, path: "c.png")',
    ),
    ['b.png', 'a/r.png'],
);
// An endnote at the caret, the caret left between its braces; \endnotes on an empty line.
const essay = 'The mill ground corn.\n\n';
const note = endnoteChanges(essay, 14, 14);
assert.equal(apply(essay, note.changes), 'The mill groun\\endnote{}d corn.\n\n');
assert.equal(note.caret, 14 + '\\endnote{'.length);
assert.throws(() => endnoteChanges(essay, 0, 3));
// A footnote likewise: its text is set at the foot of the mark's column.
const foot = footnoteChanges(essay, 9, 9);
assert.equal(apply(essay, foot.changes), 'The mill \\footnote{}ground corn.\n\n');
assert.equal(foot.caret, 9 + '\\footnote{'.length);
assert.throws(() => footnoteChanges(essay, 0, 3));
assert.equal(
    apply(essay, endnotesChanges(essay, essay.length, essay.length)),
    'The mill ground corn.\n\n\\endnotes',
);
assert.equal(apply(essay, endnotesChanges(essay, 3, 3)), 'The mill ground corn.\n\\endnotes\n\n');
assert.equal(apply('Corn.\n\n}', endnotesChanges('Corn.\n\n}', 6, 6)), 'Corn.\n\\endnotes\n}');
console.log('PASS native vocabulary source insertion without setup');

// Insert › Title: `\title{}` opens the text the caret is in, the innermost text owner's, whose
// options may hold braces; outside every text it is refused.
{
    const report =
        '\\document(footer: {\\page-number})\n\\paginate(report, footer: {x}){\nBody \\emph{text}.\n}\n';
    const made = titleChanges(report, report.indexOf('text'), report.indexOf('text'));
    assert.equal(
        apply(report, made.changes),
        '\\document(footer: {\\page-number})\n\\paginate(report, footer: {x}){\n\\title{}\n\nBody \\emph{text}.\n}\n',
    );
    assert.equal(made.caret, report.indexOf('Body') + '\\title{'.length);
    const cover = '\\page(cover){\\frame(t, x: 1in, y: 1in, width: 2in, height: 1in){Name}}';
    const framed = titleChanges(cover, cover.indexOf('Name'), cover.indexOf('Name'));
    assert.equal(
        apply(cover, framed.changes),
        '\\page(cover){\\frame(t, x: 1in, y: 1in, width: 2in, height: 1in){\\title{}\n\nName}}',
    );
    assert.throws(() => titleChanges(cover, 3, 3));
    console.log('PASS Insert Title opens the text the caret is in');
}

// A reference to an Outline target writes an id on it first when it has none (LANGUAGE §3), in
// one change list: as the subject of its options, or in options of its own; a taken name or one
// the source already spells takes a number. With an id, only the reference is written.
{
    const doc = 'See .\n\\heading{Field Methods}\n\\heading(level: 2){Methods}\n';
    const one = doc.indexOf('\\heading{'),
        two = doc.indexOf('\\heading(level');
    const range = (at) => [at, doc.indexOf('\n', at)];
    assert.equal(
        apply(doc, targetReferenceChanges(doc, 4, range(one), '', 'Field Methods', new Set())),
        'See \\ref(field-methods).\n\\heading(field-methods){Field Methods}\n\\heading(level: 2){Methods}\n',
    );
    assert.equal(
        apply(doc, targetReferenceChanges(doc, 4, range(two), '', 'Methods', new Set(['methods']))),
        'See \\ref(methods-2).\n\\heading{Field Methods}\n\\heading(methods-2, level: 2){Methods}\n',
    );
    assert.equal(
        apply(doc, targetReferenceChanges(doc, doc.length, range(one), '', '2 Results', new Set())),
        doc.replace('\\heading{', '\\heading(results){') + '\\ref(results)',
    );
    assert.equal(
        apply(doc, targetReferenceChanges(doc, 4, range(one), 'steps', '', new Set())),
        'See \\ref(steps).' + doc.slice(5),
    );
    assert.throws(() => targetReferenceChanges(doc, one + 3, range(one), '', 'x', new Set()));
    // What the reference shows, and an equation, which has no title, named by its kind and number.
    assert.equal(
        apply(doc, targetReferenceChanges(doc, 4, range(one), 'steps', '', new Set(), 'number')),
        'See \\ref(steps, show: number).' + doc.slice(5),
    );
    const maths = 'See .\n\\equation{x}\n';
    assert.equal(
        apply(
            maths,
            targetReferenceChanges(maths, 4, [6, 18], '', 'equation (1)', new Set(), 'page'),
        ),
        'See \\ref(equation-1, show: page).\n\\equation(equation-1){x}\n',
    );
    assert.equal(
        apply(doc, targetReferenceChanges(doc, 4, range(one), '', 'None', new Set())),
        doc.replace('See .', 'See \\ref(none-2).').replace('\\heading{', '\\heading(none-2){'),
    );
    assert.throws(() =>
        targetReferenceChanges('See \\block(h){T}', 0, [4, 16], '', 'T', new Set()),
    );
}
console.log('PASS a reference to an Outline target writes its id on demand');

// What the Reference dialog lists: the index's targets with an id, or one that can take one, then
// the placed elements with an id; a generated target with no id, or a name no reference reads, is
// left out, and each kind shows what it can.
{
    const listed = referenceTargets(
        [
            {
                kind: 'heading',
                label: '',
                number: '1',
                title: 'Tides',
                generated: false,
                source: [0, 9],
            },
            {
                kind: 'equation',
                label: 'mean',
                number: '(1)',
                title: '',
                generated: false,
                source: [10, 20],
            },
            {
                kind: 'heading',
                label: '',
                number: '2',
                title: 'Made',
                generated: true,
                source: [0, 0],
            },
            {
                kind: 'item',
                label: '',
                number: '3.',
                title: '',
                generated: false,
                source: [21, 30],
            },
        ],
        {
            pages: [{ id: 'map' }, { id: '@@page1' }],
            frames: [
                { id: 'side', generated: false },
                { id: 'body2', generated: true },
            ],
            stories: [{ id: 'main' }],
            flows: [{ id: 'book' }],
        },
    );
    assert.deepEqual(
        listed.map((t) => [t.kind, t.label, t.shows.join(' ')]),
        [
            ['heading', '', 'label number title label-title page'],
            ['equation', 'mean', 'label number page'],
            ['page', 'map', 'page'],
            ['frame', 'side', 'page'],
            ['story', 'main', 'page'],
            ['paginate', 'book', 'page'],
        ],
    );
}

// A break at the caret (LANGUAGE "\\break"): the paragraph splits there, its rest after the
// break; at a paragraph's start the break goes before it, at its end before the next paragraph,
// or before an empty one written for the caret. The caret stands where the next text starts.
{
    const made = (doc, at, kind = 'page') => {
        const { changes, caret } = breakChanges(doc, at, at, kind);
        const text = apply(doc, changes);
        return text.slice(0, caret) + '|' + text.slice(caret);
    };
    const doc = '\\paginate(body){One two.\n\nThree.}\n';
    assert.equal(
        made(doc, doc.indexOf(' two')),
        '\\paginate(body){One\n\n\\break(page)\n\n|two.\n\nThree.}\n',
    );
    assert.equal(
        made(doc, doc.indexOf('One'), 'column'),
        '\\paginate(body){\\break(column)\n\n|One two.\n\nThree.}\n',
    );
    assert.equal(
        made(doc, doc.indexOf('\n\nThree')),
        '\\paginate(body){One two.\n\n\\break(page)\n\n|Three.}\n',
    );
    assert.equal(
        made(doc, doc.indexOf('}'), 'frame'),
        '\\paginate(body){One two.\n\nThree.\n\n\\break(frame)\n\n|\\blankline}\n',
    );
    const crlf = 'A b.\r\n\r\nC.';
    assert.equal(made(crlf, 1), 'A\r\n\r\n\\break(page)\r\n\r\n|b.\r\n\r\nC.');
    const block = '\\story(s){\\block(note){Kept here.}}';
    assert.equal(
        made(block, block.indexOf(' here')),
        '\\story(s){\\block(note){Kept\n\n\\break(page)\n\n|here.}}',
    );
    const strong = 'A \\strong{bold words} c.';
    assert.throws(() => breakChanges(strong, strong.indexOf(' words'), strong.indexOf(' words')));
    assert.throws(() => breakChanges(doc, 0, 3));
}
