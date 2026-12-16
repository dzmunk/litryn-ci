import { test } from 'node:test';
import assert from 'node:assert/strict';
import recorded from '../../../../tests/fixtures/name_end.inc';
import { atomSource } from './vocabulary_source';

// The page's character for a byte after a name: ASCII as itself, any other as a character that
// is not ASCII, as every byte of a multi-byte character is to the native rule; -1 the end.
const char = (byte: number) => (byte < 0 ? '' : String.fromCharCode(byte));

test('an atom ends its name as the native rule does, after every pair of bytes', () => {
    const lines = recorded
        .replace(/\/\*[^]*?\*\//, '')
        .split('\n')
        .map((line) => /^"(-?\d+) ([01]+)\\n"$/.exec(line.trim()))
        .filter((m) => m !== null);
    assert.equal(lines.length, 257);
    for (const [, next, answers] of lines) {
        const byte = Number(next);
        for (let after = -1; after < 256; after++) {
            const needed = answers![answers!.length === 1 ? 0 : after + 1] === '1',
                source = `x${char(byte)}${byte < 0 ? '' : char(after)}`;
            assert.equal(
                atomSource('tab', source, 1),
                needed ? '\\tab()' : '\\tab',
                `before byte ${byte}, then ${after}`,
            );
        }
    }
});
