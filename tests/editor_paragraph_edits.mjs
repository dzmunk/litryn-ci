// Inspect the driver's changes and placement across paragraph edits.
// Verify each stage against full computation, then compare the paint,
// inspection packet and snapshot with both the full and cold controls.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { compare, typed } from './paragraph_edit_journeys.mjs';

// Plain paragraphs on several pages, each its own length: a letter typed mid-paragraph, a space
// (a word more), a second space beside it and that space deleted (the paragraph's bytes change and
// its plan inputs and lines do not, so its page is taken whole), then the first space deleted;
// then a paragraph break, which adds a space between paragraphs and so moves every later line,
// verifying every editing answer the taken edits kept (the paragraph's Text under a new token).
// The evaluated view supplies the changed ranges.
// The paragraph's nodes, made again in the shape they had, keep their handles, so every edit's
// realization and evaluated view take the last ones but for that paragraph. An edit that makes
// paragraphs again as more or fewer (a break, a join, paragraphs added or taken away) resumes the
// realization inside the story, the rest taken, and the evaluated view, semantic lists and editing
// targets take the last ones but for the range it made.
const words = ['harbour', 'quiet', 'sorting', 'gulls', 'boats', 'rocked', 'grey', 'water'];
const paragraph = (n) =>
    Array.from({ length: 50 + n }, (_, i) => words[(i * 3 + n) % words.length]).join(' ') + '.';
const prose = Buffer.from(
    '\\style(body, font-family: "Tinos", font-size: 10pt)\n' +
        '\\document(style: body)\n' +
        '\\paginate(text, width: 5in, height: 7in, margin: 1in){\n' +
        Array.from({ length: 40 }, (_, n) => paragraph(n)).join('\n\n') +
        '\n}\n',
);
const middle = prose.indexOf(paragraph(20)) + 30;
const early = prose.indexOf(paragraph(10)) + 30;
await compare(
    'plain prose',
    prose,
    [
        { from: middle, to: middle, text: 'x' },
        { from: middle + 1, to: middle + 1, text: ' ' },
        { from: middle + 2, to: middle + 2, text: ' ' },
        { from: middle + 2, to: middle + 3, text: '' },
        { from: middle + 1, to: middle + 2, text: '' },
        { from: early, to: early, text: '\n\n' },
    ],
    ['taken', 'taken', 'taken', 'taken', 'taken', 'lines'],
    ['taken', 'taken', 'taken', 'taken', 'taken', 'taken'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
    ],
);
// With no space between paragraphs, a paragraph split where the two parts' lines are the one
// paragraph's keeps every line where it stood: the split replaces one paragraph by two and the
// join two by one, each taken as a range of paragraphs replaced, every later paragraph at its
// index moved by one; a letter typed into the new paragraph is taken as its own. A split whose
// first part ends a line early adds a line: the composition places the later paragraphs from their
// plans, and the display takes their lines, moved.
const unspaced = Buffer.from(
    prose
        .toString()
        .replace('font-size: 10pt)', 'font-size: 10pt, space-before: 0pt, space-after: 0pt)'),
);
const boundary = (k) => {
    let at = unspaced.indexOf(paragraph(19));
    for (let i = 0; i <= k; ++i) at = unspaced.indexOf(' ', at + 1);
    return at;
};
const kept = boundary(5);
const added = boundary(0);
await compare(
    'split and joined',
    unspaced,
    [
        { from: kept, to: kept + 1, text: '\n\n' },
        { from: kept + 2, to: kept + 2, text: 'x' },
        { from: kept + 2, to: kept + 3, text: '' },
        { from: kept, to: kept + 2, text: ' ' },
        { from: added, to: added + 1, text: '\n\n' },
    ],
    ['taken', 'taken', 'taken', 'taken', 'lines'],
    ['taken', 'taken', 'taken', 'taken', 'taken'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
    ],
);
// A paragraph break moves the later lines by the space between paragraphs; a long insertion its
// paragraph's lines: the composition places the later paragraphs from their plans and the display
// takes their lines, moved, and the realization and evaluated view still take the last ones but for
// that paragraph. Each keeps
// the face selection, as does an accented letter Tinos holds; a letter typed after it does not,
// since a character across its edge could have changed (only an ASCII byte before an edit, and the
// start of a character after it, keep the release fallback's marks).
await compare(
    'refused',
    prose,
    [
        { from: middle, to: middle, text: '\n\n' },
        {
            from: early,
            to: early,
            text: ' and a phrase long enough to need lines of its own'.repeat(3),
        },
        { from: middle, to: middle, text: 'é' },
        // Offsets count UTF-16 units: one past the accented letter.
        { from: middle + 1, to: middle + 1, text: 'x' },
    ],
    ['lines', 'lines', 'taken', 'taken'],
    ['taken', 'taken', 'taken', 'taken'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,graph',
    ],
);
// Add and remove paragraphs at either end and in the middle. Replacing
// the first paragraph changes contexts shared with the story. Other
// pages can still be taken, moved.
const whole = 'A paragraph of its own.';
const last = prose.indexOf(paragraph(39)) + paragraph(39).length;
const first = prose.indexOf(paragraph(0));
const before = prose.indexOf(paragraph(20));
await compare(
    'added and taken away whole',
    prose,
    [
        { from: last, to: last, text: `\n\n${whole}` },
        { from: before, to: before, text: `${whole}\n\n${whole}\n\n` },
        { from: first, to: first, text: `${whole}\n\n` },
        { from: first, to: first + whole.length + 2, text: '' },
        { from: before, to: before + 2 * (whole.length + 2), text: '' },
        { from: last, to: last + whole.length + 2, text: '' },
    ],
    Array(6).fill('lines'),
    Array(6).fill('taken'),
    Array(6).fill('targets,pages,display,realization,view,semantics,faces,graph'),
);
// A paste of large type adds pages: the text is composed again at the counts its own placement
// shows, on the graph at the last ones. The compile builds the minimum graph when that graph cannot
// stand for it: a page written in the text has no last place there, so the flow is sized on the
// minimum one. What is then composed is taken from what the last one showed all the same: after a
// page written at its start, a text's lines stand on its own pages as before.
const pasted = Array.from(
    { length: 12 },
    (_, n) => `\\format(font-size: 24pt){${paragraph(n)}}`,
).join('\n\n');
await compare(
    'minimum graph',
    prose,
    [
        { from: middle, to: middle, text: 'x' },
        { from: early, to: early, text: `\n\n${pasted}\n\n` },
        { from: first, to: first, text: '\\page{}\n\n' },
    ],
    ['taken', 'lines', 'taken'],
    ['taken', 'taken', 'taken'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces',
    ],
);
// What calls in the text make is collected on the graph at the last counts too, whichever of them
// the edit makes again: none, the one in its paragraph, one that it adds. A shape that a call is
// declared to return is the graph's own; the pictures in what others return are read by a graph
// made with them, for which the minimum graph is built.
const commands =
    '\\command(folio){ return doc.page_number() }\n' +
    '\\command(mark, takes: inline){ return doc.strong{body} }\n' +
    '\\command(shape, returns: visual){ return doc.rectangle{width = 3 * mm, height = 2 * mm} }\n' +
    '\\command(box){ return doc.rectangle{width = 3 * mm, height = 2 * mm} }\n';
const calling = (at, call) =>
    Buffer.from(
        prose
            .toString()
            .replace('\\document', `${commands}\\document`)
            .replace(paragraph(at), `${paragraph(at)} And ${call} here.`),
    );
const typedAt = (source, n, text) => {
    const at = source.indexOf(paragraph(n)) + 30;
    return { from: at, to: at, text };
};
for (const [label, call, graph] of [
    ['a call in text', 'page \\folio', ',graph'],
    ['a call with a body in text', '\\mark{what}', ',graph'],
    ['a shape a call returns in text', '\\shape', ',graph'],
    ['a picture in what a call returns', '\\box', ''],
]) {
    const source = calling(30, call);
    const stages = `targets,pages,display,realization,view,semantics,faces${graph}`;
    await compare(
        label,
        source,
        [
            typedAt(source, 35, 'x'),
            typedAt(source, 30, 'x'),
            typedAt(source, 20, 'x'),
            typedAt(source, 10, '\\mark{more} '),
        ],
        Array(4).fill('taken'),
        Array(4).fill('taken'),
        Array(4).fill(stages),
    );
}
// A letter replaced in each of many paragraphs in turn, under verify, which builds every taken
// stage again in full and refuses a difference: each layout takes the lines before and after its
// paragraph from the last one by reference, which held them from the ones before it, until there
// are too many such ranges and the records are copied into one.
const short = (n) =>
    Array.from({ length: 14 + (n % 5) }, (_, i) => words[(i * 3 + n) % words.length]).join(' ') +
    '.';
const many = Buffer.from(
    '\\style(body, font-family: "Tinos", font-size: 10pt)\n' +
        '\\document(style: body)\n' +
        '\\paginate(text, width: 5in, height: 7in, margin: 1in){\n' +
        Array.from({ length: 72 }, (_, n) => short(n)).join('\n\n') +
        '\n}\n',
);
const starts = [];
for (let at = many.indexOf('{\n') + 2, n = 0; n < 72; ++n) {
    starts.push(at);
    at = many.indexOf('\n\n', at) + 2;
}
const replaced = await typed(
    many,
    starts.map((at) => ({ from: at + 20, to: at + 21, text: 'x' })),
    { LITRYN_PUBLICATION_REUSE: 'verify' },
);
for (const [k, r] of replaced.entries()) {
    assert.deepEqual([r.outcome, r.composed], ['taken', 'taken'], `many paragraphs: edit ${k}`);
    // Each its paragraph's first: made again in its shape, it keeps its nodes' handles.
    assert(
        r.stages.endsWith('realization,view,semantics,faces,graph'),
        `many paragraphs: edit ${k} takes the realization`,
    );
}
// A paragraph parted by a note, typed into after the note, the letter deleted, then typed into a
// line later: the lines before pass on with their cells, and the paragraph still starts at its
// first letter only. Verify compares every cell's sentence and paragraph edges with a full
// capture's.
const noted = await fs.readFile('examples/footnotes.litryn');
const [power, twice] = ['with no other power', 'Twice a day'].map((text) => {
    const at = noted.indexOf(text);
    assert(at > 0, text);
    return at + 3;
});
await typed(
    noted,
    [
        { from: power, to: power, text: 'x' },
        { from: power, to: power + 1, text: '' },
        { from: twice, to: twice, text: ' zz' },
        { from: twice, to: twice + 3, text: '' },
    ],
    { LITRYN_PUBLICATION_REUSE: 'verify' },
);
console.log('PASS driven paragraph edits match full and cold renders');

// Pages holding notes: a page's items are its text's lines and its notes', far past the text, two
// runs when other pages' lines start between them. Typed into a line of its own, every page the
// display matched is taken whole, and every line it took singly from the last one is proved to read
// what it read, moved (pageReuse: the pages matched and those taken whole, then the lines so taken
// and those proved). On two of these pages the words before a note's number moved otherwise than the
// note: the text's last, before the first note, and those of a note called before the edit, before
// the first one called after it.
{
    const paragraphs = Array.from(
        { length: 40 },
        (_, i) =>
            `Paragraph ${i + 1} runs on for a while with words enough to fill several lines of ` +
            `the small page${i % 3 ? '' : `\\footnote{Note ${i + 1} on its page.}`}, and ends.`,
    );
    paragraphs.splice(30, 0, 'Short one.');
    const source = Buffer.from(
        '\\document(font-size: 11pt, leading: 14pt, size: a6, margin: 0.5in)\n' +
            `\\paginate(essay){\n${paragraphs.join('\n\n')}\n}\n`,
    );
    const at = source.indexOf('Short one.') + 3;
    const [r] = await typed(source, [{ from: at, to: at, text: 'x' }], {
        LITRYN_PUBLICATION_REUSE: 'verify',
    });
    assert(r.pageReuse[2] > 2, 'the display matches pages of the last one');
    assert.equal(r.pageReuse[3], r.pageReuse[2], 'each page matched is taken whole');
    assert(r.pageReuse[4] > 0, 'the display takes lines from the last one');
    assert.equal(r.pageReuse[7], r.pageReuse[4], 'each taken line is proved to read what it read');
    // A paragraph with no note of its own is taken as in a story without notes: the bodies of
    // earlier marks lie in a separate range. The unchanged placement of both ranges lets
    // the display retain pages after the edit, on insertion and deletion. One holding a mark
    // takes the realization, view, editing targets and semantic lists too, each made again for
    // its chunk alone. Placement takes the change even in the paragraph with the mark.
    const noted = source.indexOf('Paragraph 4 runs') + 3;
    await compare(
        'a story with footnotes',
        source,
        [
            { from: at, to: at, text: 'x' },
            { from: at, to: at + 1, text: '' },
            { from: noted, to: noted, text: 'x' },
        ],
        Array(3).fill('taken'),
        ['taken', 'taken', 'taken'],
        Array(3).fill('targets,pages,display,realization,view,semantics,faces,graph'),
    );
}
console.log("PASS a page's notes are a run of their own: its lines are taken one by one");
console.log("PASS typing into a story with footnotes takes the edit as its paragraph's");

// The bundled example's justified prose, whose paragraphs repeat: typed into in its middle, the
// lines around the edit are built as taking equal lines elsewhere would build them.
const example = await fs.readFile('examples/editor-prose-100.litryn');
const text = example.toString('latin1');
const at = text.indexOf('. ', Math.floor(text.length / 2)) + 2;
assert(at > 1, 'a sentence end to type at');
await compare(
    'examples/editor-prose-100.litryn',
    example,
    [
        { from: at, to: at, text: 'x' },
        { from: at, to: at + 1, text: '' },
    ],
    ['taken', 'taken'],
    ['taken', 'taken'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
    ],
);
console.log("PASS typing into a bundled example takes the edit as its paragraph's");
