import { test } from 'node:test';
import assert from 'node:assert/strict';
import { base64Bytes, base64Decode, base64Encode } from './base64';

const all = Uint8Array.from({ length: 256 }, (_, i) => i);

test('bytes go to base64 and back exactly, at every length of a last chunk', () => {
    for (const length of [0, 1, 2, 3, 4, 255, 256, 0x8001]) {
        const bytes = Uint8Array.from({ length }, (_, i) => all[(i * 7) % 256]!);
        const text = base64Encode(bytes);
        assert.equal(text, btoa(String.fromCharCode(...bytes)));
        assert.deepEqual(base64Bytes(text), bytes);
    }
});

test('only canonical base64 decodes: no space, no missing padding, no spare bits set', () => {
    for (const text of ['QQ', 'QR==', 'QUJD\n', ' QUJD', 'QU=D', 'Q===', 'QUJD!', '=']) {
        assert.equal(base64Decode(text), null, JSON.stringify(text));
        assert.throws(() => base64Bytes(text));
    }
    assert.deepEqual(base64Decode(''), new Uint8Array());
});
