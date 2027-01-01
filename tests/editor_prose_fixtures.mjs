// Immutable capacity corpus v1. Existing examples/work fixtures remain controls.
import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { storyBody } from './story_fixture.mjs';
export const corpusVersion = 1;
export const paragraph =
    'Typography begins with words and spaces. A paragraph can choose its lines together so that a short word on one line leaves more room for the next sentence. The native engine measures every glyph from the supplied font.';
// The same measure in words whose letters EB Garamond joins (fi, ff, fl, ffi) and Tinos has no
// glyphs for: the counted work's text in that face (tests/counted_work_checks.h).
export const joinedParagraph =
    'Typography begins with words and spaces. The first five offices filled a difficult final page, and a fine fluent finish fits the next sentence. An efficient figure reflects every glyph of the official font.';
const alternatives = [
    [
        'Typography',
        'Composition',
        'words and spaces',
        'type and spacing',
        'native engine',
        'layout engine',
    ],
    ['Typography', 'Book design', 'short word', 'brief word', 'next sentence', 'following phrase'],
    [
        'Typography',
        'Good writing',
        'its lines together',
        'line endings together',
        'supplied font',
        'chosen font',
    ],
];
export function variedParagraph(i) {
    let p = paragraph;
    const a = alternatives[i % alternatives.length];
    for (let j = 0; j < a.length; j += 2) p = p.replace(a[j], a[j + 1]);
    return p;
}
// Blank lines frame the body, so splitting on them yields [head, ...paragraphs, closing brace].
export function documentSource(
    body,
    {
        auto = true,
        tracking = false,
        language = 'en-us',
        optical = true,
        expansion = true,
        family = 'Tinos',
    } = {},
) {
    return `\\style(basic, font-family:"${family}",font-size:12pt,language:"${language}", align:justify,hyphenate:${auto ? 'true' : 'false'},${expansion ? 'glyph-scaling:(min:99%,max:101%),' : ''}${tracking ? 'letter-spacing:(min:-0.4%,max:0.8%),' : ''}protrusion:${optical ? 'true' : 'false'})
\\document(style: basic)\n\\paginate(text,margin:(top:0.75in,right:1in,bottom:0.75in,left:1in)){\n\n${body}\n\n}\n`;
}
export function fixtures() {
    const rows = [];
    const add = (name, body, options = {}) =>
        rows.push({ name, source: documentSource(body, options), body });
    for (const n of [1, 10, 100])
        for (const varied of [false, true])
            for (const tracking of [false, true])
                add(
                    `${varied ? 'varied' : 'repeated'}-prose-${n}${tracking ? '-tracking' : ''}`,
                    Array.from({ length: n }, (_, i) =>
                        varied ? variedParagraph(i) : paragraph,
                    ).join('\n\n'),
                    { tracking },
                );
    const words = [
        'small',
        'paragraph',
        'clear',
        'hyphenation',
        'words',
        'composition',
        'native',
        'type',
    ];
    for (const n of [32, 128, 512, 1024])
        for (const varied of [false, true])
            for (const auto of [false, true])
                add(
                    `${varied ? 'varied' : 'repeated'}-words-${n}-${auto ? 'auto' : 'off'}`,
                    Array.from({ length: n }, (_, i) =>
                        varied ? words[i % words.length] : 'hyphenation',
                    ).join(' '),
                    { auto },
                );
    add('unbreakable', 'a'.repeat(8192));
    add(
        'surrounded-unbreakable',
        `Short words before the token. ${'a'.repeat(8192)} Short words after the token.`,
    );
    add('formatting-leaves', Array(128).fill('\\strong{hyphenation}').join(' '));
    add('short-paragraphs-1000', Array(1000).fill('Alpha beta. Hello.').join('\n\n'), {
        auto: false,
    });
    // A language whose tag finds no hyphenation patterns.
    add('unavailable-ja', paragraph, { language: 'ja' });
    const english = readFileSync(
        new URL('../examples/editor-typography.litryn', import.meta.url),
        'utf8',
    );
    const body = storyBody(english);
    // Keep the existing body, page/font/language; only the document's own options change.
    const open = english.indexOf('\\document(') + '\\document('.length,
        end = english.indexOf(')\n\\paginate(', open);
    const book = `align: justify, hyphenate: true, glyph-scaling: (min: 99%, max: 101%), protrusion: true`;
    rows.push({
        name: 'english-book',
        body,
        source: english.slice(0, open) + book + english.slice(end),
    });
    const danish = readFileSync(
        new URL('../examples/editor-danish.litryn', import.meta.url),
        'utf8',
    );
    rows.push({
        name: 'danish-original',
        body: storyBody(danish),
        source: danish,
    });
    const da = [
        'København har grønne træer og blåbær.',
        'Æbler og øer hører til denne danske tekst.',
        'En læser vælger ordene og læser afsnittet igen.',
    ];
    add(
        'danish-varied',
        Array.from(
            { length: 24 },
            (_, i) => da[i % 3] + ' ' + da[(i + 1) % 3] + ' ' + da[(i + 2) % 3],
        ).join('\n\n'),
        { language: 'da' },
    );
    const authority = readFileSync(
        new URL('../examples/editor-authority.litryn', import.meta.url),
        'utf8',
    );
    rows.push({ name: 'mixed-authority-control', source: authority, body: authority });
    return rows.map((row) => ({
        ...row,
        corpusVersion,
        bytes: Buffer.byteLength(row.source),
        bodyCharacters: row.body.length,
        paragraphs: row.body.split('\n\n').length,
        words: row.body.trim().split(/\s+/u).length,
        sha256: createHash('sha256').update(row.source).digest('hex'),
    }));
}
