// Bytes as base64 and back in the browser's own coders, Uint8Array's toBase64 and fromBase64:
// coding in script, a character at a time, takes seconds for the megabytes a project's faces and
// images carry. A runtime without them (an older test engine) codes in script.
type Encoder = { toBase64?: () => string };
type Decoder = {
    fromBase64?: (
        text: string,
        options: { lastChunkHandling: 'strict' },
    ) => Uint8Array<ArrayBuffer>;
};

/** Base64 as written once: the alphabet in whole chunks, padded at the end alone, its last chunk's
 * spare bits zero (checked by the decoder). Checked in one linear scan: a pattern repeating a group
 * per chunk overflows the expression engine's stack on the megabytes of a project. */
function canonical(text: string) {
    const body = text.endsWith('==')
        ? text.slice(0, -2)
        : text.endsWith('=')
          ? text.slice(0, -1)
          : text;
    return text.length % 4 === 0 && !/[^A-Za-z0-9+/]/.test(body);
}

/** The bytes as base64. */
export function base64Encode(bytes: Uint8Array) {
    const own = (bytes as Encoder).toBase64;
    if (own) return own.call(bytes);
    let text = '';
    for (let i = 0; i < bytes.length; i += 0x8000)
        text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
    return btoa(text);
}

/** The bytes of canonical base64, else null: the one spelling `base64Encode` gives, so a text
 * that decodes is exactly the text those bytes encode to. */
export function base64Decode(text: string): Uint8Array<ArrayBuffer> | null {
    if (typeof text !== 'string' || !canonical(text)) return null;
    const own = (Uint8Array as Decoder).fromBase64;
    if (own) {
        try {
            return own.call(Uint8Array, text, { lastChunkHandling: 'strict' });
        } catch {
            return null;
        }
    }
    const bytes = Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
    return base64Encode(bytes) === text ? bytes : null;
}

/** The bytes of canonical base64; anything else is refused. */
export function base64Bytes(text: string) {
    const bytes = base64Decode(text);
    if (!bytes) throw Error('Invalid base64 bytes.');
    return bytes;
}
