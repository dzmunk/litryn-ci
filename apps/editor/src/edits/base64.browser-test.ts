import { assert, test } from '../testing/browser_harness';
import { base64Decode, base64Encode } from './base64';

test("the browser's own coders give canonical base64 and refuse any other", async () => {
    assert.ok(
        typeof (Uint8Array as { fromBase64?: unknown }).fromBase64 === 'function',
        'the browser has Uint8Array.fromBase64',
    );
    // Twelve megabytes: as many as a project's faces and images carry.
    const bytes = Uint8Array.from({ length: 12 << 20 }, (_, i) => (i * 31) % 256);
    const text = base64Encode(bytes);
    const back = base64Decode(text)!;
    assert.equal(back.length, bytes.length, 'twelve megabytes, whole');
    assert.ok(
        back.every((b, i) => b === bytes[i]),
        'exactly',
    );
    for (const bad of ['QR==', 'QUJD\n', 'QQ', 'Q==='])
        assert.equal(base64Decode(bad), null, JSON.stringify(bad));
});
