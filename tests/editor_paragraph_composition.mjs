// Each scoped paragraph is compared with a separately composed document using
// explicit root settings. This oracle does not use the paragraph cascade.
import assert from 'node:assert/strict';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
const make = () =>
    new EditorWorker(path.resolve(process.argv[2]), [
        'Tinos',
        ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
            path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
        ),
    ]);
const root = (composition) =>
    `\\style(basic,font-family:"Tinos",font-size:12pt,language:"en-us",${composition})
\\document(style:basic)\n`;
const text = '\\paginate(text,width:2.5in,margin:(top:0in,right:0.75in,bottom:0in,left:0.75in))';
const inStory = (body) => `${text}{${body}}\n`;
const defaults = 'align:justify,hyphenate:true';
const rows = [
    { text: 'Some hyphenation', scope: '', resolved: defaults },
    {
        text: 'Some hyphenation',
        scope: 'Off',
        resolved: 'align:justify,hyphenate:false',
    },
    {
        text: 'Some hyphenation',
        scope: 'Fewer',
        resolved: defaults + ',scoring:(auto-hyphen-penalty:100000)',
    },
    {
        text: 'Some hyphenation',
        scope: 'Fewer,scoring:(auto-hyphen-penalty:0)',
        resolved: defaults,
    },
    {
        text: 'Some hyphenation',
        scope: 'hyphenate:false,align:start',
        resolved: 'align:start,hyphenate:false',
    },
    {
        text: '“Hello.” Some hyphenation',
        scope: 'Adjust',
        resolved:
            defaults +
            ',glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-0.4%,max:0.8%),protrusion:true',
    },
    { text: 'Some hyphenation', scope: '', resolved: defaults },
    // Desired spacing (LANGUAGE §6) merges by part, justified and ragged.
    {
        text: 'Some hyphenation in a loose paragraph',
        scope: 'Loose',
        resolved:
            defaults + ',word-spacing:(desired:120%,max:150%),letter-spacing:(desired:1%,max:2%)',
    },
    {
        text: 'Some hyphenation in a ragged paragraph',
        scope: 'hyphenate:false,align:start,word-spacing:(desired:85%)',
        resolved: 'align:start,hyphenate:false,word-spacing:(desired:85%)',
    },
    {
        text: 'Some hyphenation in a loose paragraph',
        scope: 'Loose,word-spacing:(desired:100%)',
        resolved:
            defaults + ',word-spacing:(desired:100%,max:150%),letter-spacing:(desired:1%,max:2%)',
    },
    // With glyph scaling, a letter range and protrusion, over several justified lines.
    {
        text: '“Some hyphenation” over a few justified lines, with (quoted) words.',
        scope: 'Adjust,word-spacing:(desired:90%),letter-spacing:(desired:0.2%)',
        resolved:
            defaults +
            ',glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-0.4%,desired:0.2%,max:0.8%),protrusion:true,word-spacing:(desired:90%)',
    },
];
const declarations = String.raw`\style(Off,hyphenate:false)
\style(Fewer,scoring:(auto-hyphen-penalty:100000))
\style(Adjust,glyph-scaling:(min:99%,max:101%),letter-spacing:(min:-0.4%,max:0.8%),protrusion:true)
\style(Loose,word-spacing:(desired:120%,max:150%),letter-spacing:(desired:1%,max:2%))
`;
const compose = async (source) => {
    const w = make();
    try {
        await w.request(1, 1, 0, 0, Buffer.from(source));
        await w.request(8, 1, 1, 1);
        const r = await w.request(6, 1, 0, 1);
        assert.equal(
            r.renderStatus,
            0,
            JSON.stringify({
                source,
                outcome: r.documentOutcome,
                phase: r.phase,
                diagnostic: r.diagnostic,
                usage: r.usage,
            }),
        );
        const warm = await w.request(6, 1, 0, 1);
        assert.equal(warm.renderStatus, 0);
        assert.deepEqual(warm.usage.lineDetails, r.usage.lineDetails);
        return r.usage;
    } finally {
        w.close();
    }
};
const facts = (u) => u.lineDetails.map(({ line, page, ...values }) => values);
for (let start = 0; start < rows.length; start += 4) {
    const group = rows.slice(start, start + 4);
    const expected = [];
    let hyphens = 0,
        spaces = 0,
        expansion = 0,
        tracking = 0,
        optical = 0;
    for (const row of group) {
        const r = await compose(root(row.resolved) + inStory(row.text));
        const scoped = await compose(
            root(defaults) +
                declarations +
                inStory(row.scope ? `\\block(${row.scope}){${row.text}}` : row.text),
        );
        assert.deepEqual(facts(scoped), facts(r));
        expected.push(...facts(r));
        hyphens += r.automaticBreaks;
        spaces += r.spaces;
        expansion += r.expansion;
        tracking += r.tracking;
        optical += r.optical;
    }
    const source =
        root(defaults) +
        declarations +
        inStory(
            group.map((r) => (r.scope ? `\\block(${r.scope}){${r.text}}` : r.text)).join('\n\n'),
        );
    const actual = await compose(source);
    assert(expected.length <= 16);
    assert.deepEqual(facts(actual), expected);
    assert.equal(actual.automaticBreaks, hyphens);
    assert.equal(actual.spaces, spaces);
    assert.equal(actual.expansion, expansion);
    assert.equal(actual.tracking, tracking);
    assert.equal(actual.optical, optical);
    console.log(
        JSON.stringify({
            group: start,
            lines: expected.length,
            hyphens,
            spaces,
            expansion,
            tracking,
            optical,
            independentRootReference: true,
            warm: true,
        }),
    );
}
// Typed Lua bridge resolves the declared style through the same native owner.
// Forwarded source and generated text must have identical layout, without
// claiming inverse editing authority for the generated text.
for (const body of ['doc.forward(body)', 'doc.text("Some hyphenation")']) {
    const source =
        root(defaults) +
        declarations +
        `\\command(styled, takes: inline, returns: blocks){ return doc.block({style='Fewer', body=${body}}) }\n${text}{\\styled{Some hyphenation}}\n`;
    const actual = await compose(source);
    const expected = await compose(
        root(defaults + ',scoring:(auto-hyphen-penalty:100000)') + inStory('Some hyphenation'),
    );
    assert.deepEqual(facts(actual), facts(expected));
    assert.equal(actual.automaticBreaks, 0);
    console.log(JSON.stringify({ typedStyle: true, body, independentRootReference: true }));
}

// Real source-revealed authority edits forwarded Content. Generated Content has
// no editable source range, even when its typography is identical.
for (const generated of [false, true]) {
    const worker = make();
    const source =
        root(defaults) +
        declarations +
        `\\command(styled, takes: inline, returns: blocks){ return doc.block({style='Fewer', body=${generated ? 'doc.text("Some hyphenation")' : 'doc.forward(body)'}}) }\n${text}{\\styled{Some hyphenation}}\n`;
    try {
        await worker.request(1, 1, 0, 0, Buffer.from(source));
        await worker.request(8, 1, 1, 1);
        assert.equal((await worker.request(6, 1, 0, 1)).renderStatus, 0);
        const bookmark = Buffer.alloc(120),
            at = source.lastIndexOf('Some hyphenation');
        bookmark.writeBigUInt64BE(BigInt(at), 24);
        bookmark.writeBigUInt64BE(BigInt(at + 4), 32);
        const revealed = await worker.request(13, 1, 0, 1, bookmark);
        if (generated) {
            assert(!revealed.reveal);
            assert.equal(revealed.source, Buffer.from(source).toString('base64'));
        } else {
            assert.equal(revealed.status, 0);
            assert(revealed.reveal);
            const edit = Buffer.alloc(88 + 5);
            revealed.reveal.forEach((v, i) => edit.writeBigUInt64BE(BigInt(v), 8 * i));
            edit.write('Other', 88);
            const changed = await worker.request(3, 1, 2, 1, edit);
            assert.equal(changed.status, 0);
            assert(changed.committed);
            assert.equal(changed.projection, source.slice(0, at) + 'Other' + source.slice(at + 4));
            const undone = await worker.request(4, 1, 3, 2);
            assert.equal(undone.projection, source);
        }
    } finally {
        worker.close();
    }
}
// A paragraph set with lines beyond its tolerance is a Problem (4040), a warning that never
// blocks the render, over its first such line's text; set wide, its one line is its last, within
// tolerance, and none is listed.
for (const width of ['2.5in', '9in']) {
    const source = `\\style(basic,font-family:"Tinos",font-size:10pt,align:justify)
\\document(style:basic)
\\paginate(text,width:${width},margin:(top:0in,right:0.75in,bottom:0in,left:0.75in)){A paragraph with incomprehensibilities and characteristically extraordinary words.}
`;
    const w = make();
    try {
        await w.request(1, 1, 0, 0, Buffer.from(source));
        await w.request(8, 1, 1, 1);
        const r = await w.request(6, 1, 0, 1);
        assert.equal(
            r.renderStatus,
            0,
            JSON.stringify([r.diagnostic, r.problems, r.documentOutcome, r.phase]),
        );
        const warned = r.problems.filter((p) => p.code === 4040);
        if (width === '2.5in') {
            assert.equal(warned.length, 1, JSON.stringify(r.problems));
            // Its first line is within twice its ranges; the line the long word starts is not.
            assert.equal(warned[0].from, source.indexOf('incomprehensibilities'));
            assert(warned[0].to > warned[0].from);
        } else {
            assert.equal(warned.length, 0, JSON.stringify(r.problems));
        }
    } finally {
        w.close();
    }
}
// A paragraph with a line wider than the space it has is a Problem too (4043), over that line's
// text, though an earlier one is beyond its tolerance; the document exports.
{
    const source = `\\style(basic,font-family:"Tinos",font-size:10pt,align:justify,hyphenate:false)
\\document(style:basic)
\\paginate(text,width:1.6in,margin:0.2in){I am characteristically so ${'wide'.repeat(8)}.}
`;
    const w = make();
    try {
        await w.request(1, 1, 0, 0, Buffer.from(source));
        await w.request(8, 1, 1, 1);
        const r = await w.request(6, 1, 0, 1);
        assert.equal(r.renderStatus, 0, JSON.stringify([r.diagnostic, r.problems, r.phase]));
        const warned = r.problems.filter((p) => p.code === 4040 || p.code === 4043);
        assert.deepEqual(
            warned.map((p) => [p.code, p.from]),
            [[4043, source.indexOf('widewide')]],
        );
        const publication = Buffer.alloc(8);
        publication.writeBigUInt64BE(BigInt(r.publication));
        assert.equal((await w.request(45, 1, 0, 1, publication)).preflight.blocked, 0);
    } finally {
        w.close();
    }
}
// Text in a language with no hyphenation patterns, in a paragraph that hyphenates, is a Problem
// (4041) over its run, a warning that never blocks; with hyphenation off nothing is listed.
for (const hyphenate of [true, false]) {
    const source = `\\style(basic,font-family:"Tinos",hyphenate:${hyphenate})
\\document(style:basic)
\\paginate(text){Patterned, \\format(language: ja){comme il se doit}.}
`;
    const w = make();
    try {
        await w.request(1, 1, 0, 0, Buffer.from(source));
        await w.request(8, 1, 1, 1);
        const r = await w.request(6, 1, 0, 1);
        assert.equal(r.renderStatus, 0, JSON.stringify([r.diagnostic, r.problems, r.phase]));
        const warned = r.problems.filter((p) => p.code === 4041);
        if (hyphenate) {
            assert.equal(warned.length, 1, JSON.stringify(r.problems));
            assert.equal(warned[0].from, source.indexOf('comme'));
            assert.equal(warned[0].to, source.indexOf('}.}'));
        } else {
            assert.equal(warned.length, 0, JSON.stringify(r.problems));
        }
    } finally {
        w.close();
    }
}
console.log(
    'PASS typed declared styles: actual forwarded source replacement and Undo; generated text stays read-only',
);
