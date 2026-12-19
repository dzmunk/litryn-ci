// The paragraph-local fast path (PUBLISHING "The paragraph-local edit"): typing one
// character into a plain paragraph, or splitting or joining paragraphs, whose lines keep their
// count and extents takes the edit as those paragraphs', its composition composing them alone, and
// its render is the full build's. Under LITRYN_PUBLICATION_REUSE=verify
// every taken stage is checked against its full computation; LITRYN_PARAGRAPH_EDITS=full and the
// cold route paint, inspect and snapshot the same bytes. An edit the proof cannot take names why.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { compare, typed } from './paragraph_edit_journeys.mjs';

// Plain paragraphs on several pages, each its own length: a letter typed mid-paragraph, a space
// (a word more), a second space beside it and that space deleted (the paragraph's bytes change and
// its plan inputs and lines do not, so its page is taken whole), then the first space deleted;
// then a paragraph break, which adds a space between paragraphs and so moves every later line,
// verifying every editing answer the taken edits kept (the paragraph's Text under a new token).
// Its records alone prove the rest of the story's editing targets and semantic lists, moved, and
// the items of each page the display matched where it stood and holding none of the paragraph's.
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
// Paragraphs added whole replace none, and paragraphs taken away whole leave none: before another,
// after the last and before the first, then each taken away again, the one beside them standing on
// both sides of the range. A change in the middle moves the lines that follow. The composer
// takes a range ending the story, with no lines following it, and the display takes the pages
// before it. The first paragraph's range begins with the story's own contexts, which no range
// replaces, so the composition is the full build's; the realization walks it from the text's start,
// and the view, editing targets and semantic lists take the rest.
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
    ['lines', 'lines', 'contexts', 'contexts', 'lines', 'lines'],
    ['taken', 'taken', 'none', 'none', 'taken', 'taken'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,realization,view,semantics,faces,graph',
        'targets,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,display,realization,view,semantics,faces,graph',
    ],
);
// The compile builds the minimum graph when the graph at the last counts cannot stand for it: a
// paste of large type that adds pages, which neither those counts nor the estimate from them (at
// the rate of the pages before) place, sizes the flow on it; and a call in text reads document
// semantics collected on it.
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
    ],
    ['taken', 'lines'],
    ['taken', 'store'],
    [
        'targets,pages,display,realization,view,semantics,faces,graph',
        'targets,pages,realization,view,semantics,faces',
    ],
);
const called = Buffer.from(
    prose
        .toString()
        .replace('\\document', '\\command(folio){ return doc.page_number() }\n\\document')
        .replace(paragraph(30), `${paragraph(30)} Page \\folio.`),
);
await compare(
    'a call in text',
    called,
    [
        {
            from: called.indexOf(paragraph(20)) + 30,
            to: called.indexOf(paragraph(20)) + 30,
            text: 'x',
        },
    ],
    ['none'],
    ['none'],
    ['faces'],
);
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
console.log(
    'PASS a paragraph-local edit renders as the full build, verified, and refusals name why',
);

// Pages holding notes: a page's items are its text's lines and its notes', far past the text, two
// runs when other pages' lines start between them. Typed into a line of its own, every line the
// display took from the last one takes its items piece too (pageReuse: lines taken from the last
// display, then those whose piece was taken).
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
    assert(r.pageReuse[4] > 0, 'the display takes lines from the last one');
    assert.equal(r.pageReuse[7], r.pageReuse[4], 'each taken line takes its items piece');
    // A paragraph with no note of its own is taken as in a story without notes: the bodies of
    // marks before it are later paragraphs whose source did not move, and the pages holding them
    // are proved line by line, and the composer places the paragraphs after it as they were; its
    // realization, view and editing targets are the last ones but for it. One holding a mark
    // takes the realization, view, editing targets and semantic lists too, each made again for
    // its chunk alone; its lines are composed again with its story.
    const noted = source.indexOf('Paragraph 4 runs') + 3;
    await compare(
        'a story with footnotes',
        source,
        [
            { from: at, to: at, text: 'x' },
            { from: at, to: at + 1, text: '' },
            { from: noted, to: noted, text: 'x' },
        ],
        ['taken', 'taken', 'content'],
        ['taken', 'taken', 'none'],
        [
            'targets,realization,view,semantics,faces,graph',
            'targets,realization,view,semantics,faces,graph',
            'targets,realization,view,semantics,faces,graph',
        ],
    );
}
console.log("PASS a page's notes are a run of their own: its lines take their pieces");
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
