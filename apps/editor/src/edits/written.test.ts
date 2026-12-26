import { test } from 'node:test';
import assert from 'node:assert/strict';
import { around, commandAt, entries } from './written.ts';

/** The commands round `word`, the outermost first. */
const round = (source: string, word = 'WORD') =>
    around(source, source.indexOf(word), source.indexOf(word) + word.length).map((c) => c.name);

test('the commands round a place are read through what text and options may hold', () => {
    const cases: [string, string[]][] = [
        ['WORD', []],
        ['\\paginate{a \\strong{b} WORD}', ['paginate']],
        ['\\paginate(main, header: {a ) "}){a " ( [[ WORD ]] \\} \\{ \\\\}', ['paginate']],
        ['\\paginate{\\emph {\\strong\n  {WORD}}}', ['paginate', 'emph', 'strong']],
        // A blank line ends an unclosed line of text, never the text it stands in.
        ['\\paginate{\\strong{half\n\nWORD}', ['paginate']],
        ['\\paginate{\\quote{One.\n\nWORD}}', ['paginate', 'quote']],
        ['\\paginate{\\strong{half\r\n WORD}}', ['paginate', 'strong']],
        ['\\paginate{\\strong{half\r\n \r\nWORD}', ['paginate']],
        ['\\paginate{\\verb[=[}]]]=] \\verb{{\\}} \\(\\frac{a}{b} \\\\ |\\) WORD}', ['paginate']],
        ['\\paginate{\\(\\{\\) x_{\\}} WORD}', ['paginate']],
        ['\\paginate{a\n -- it is } not over\n--b{WORD}}', ['paginate']],
        ['\\paginate{a -- b\\link([[)]] -- c )\n){WORD}}', ['paginate', 'link']],
        ['\\verbatim[[\\table{\\row{WORD}}]]', ['verbatim']],
        [
            '\\command(x){local s = "}" -- }\n t = {[[}]]}}\n\\story{\\house.box{WORD}}',
            ['story', 'house.box'],
        ],
        ['\\page{ -- }\n\\frame(shape: \\ellipse(width: 1in)){WORD}}', ['page', 'frame']],
        ['\\figure{\\dot -- }\n\\caption{a -- b WORD}--}\n}', ['figure', 'caption']],
    ];
    for (const [source, names] of cases) assert.deepEqual(round(source), names, source);
});

test('options are parted at their own commas, each with its name, its value and no comment', () => {
    const s = `\\table(wide, -- a, b
      column-widths : [1fr, (a + b)] , alt:"a, \\"b)" -- the last
    )  {x}`;
    const call = commandAt(s, 0)!;
    assert.deepEqual(
        entries(s, call.open, call.close).map((e) => [e.name, s.slice(e.value, e.to)]),
        [
            ['', 'wide'],
            ['column-widths', '[1fr, (a + b)]'],
            ['alt', '"a, \\"b)"'],
        ],
    );
    assert.equal(s.slice(call.bodyFrom, call.bodyTo), 'x');
    assert.equal(call.to, s.length);
});
