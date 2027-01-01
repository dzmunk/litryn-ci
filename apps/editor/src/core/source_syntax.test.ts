import { test } from 'node:test';
import assert from 'node:assert/strict';
import { StringStream } from '@codemirror/language';
import { litrynSyntax } from './source_syntax';

function marked(source: string) {
    const spans: string[] = [];
    litrynSyntax.parser.parse(source).iterate({
        enter(node) {
            if (!node.type.isTop) spans.push(source.slice(node.from, node.to));
        },
    });
    return spans;
}

test('highlighting passes over ordinary prose as a run without searching the remaining line for each character', () => {
    const original = StringStream.prototype.match;
    let attempts = 0;
    let searches = 0;
    StringStream.prototype.match = function (pattern, consume, folded) {
        attempts++;
        if (pattern instanceof RegExp && !pattern.source.startsWith('^')) searches++;
        return original.call(this, pattern, consume, folded);
    };
    try {
        const words = 'At the shore 日本 '.repeat(400);
        const source = words + '\\emph{shore} 16pt';
        assert.deepEqual(marked(source), ['\\emph', '16pt']);
        assert(attempts < 32, `${attempts} matches on plain prose`);
        assert.equal(searches, 0);
    } finally {
        StringStream.prototype.match = original;
    }
});

test('highlights still find commands, quoted text, numbers, colours, comments and literal groups across lines', () => {
    const source =
        '  -- the coast\nabc\\name.x(size: 12.5pt, value: "north", color: #0A0ac8) words3mm #sea \\verb[=[abc\nend]=] tail';
    assert.deepEqual(marked(source), [
        '  -- the coast',
        '\\name.x',
        '12.5pt',
        '"north"',
        '#0A0ac8',
        '3mm',
        '\\verb',
        '[=[abc',
        'end]=]',
    ]);
});
