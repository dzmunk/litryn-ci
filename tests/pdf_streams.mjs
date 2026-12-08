// A PDF as text to search, every stream the writer compressed (OUTPUT "PDF output size")
// inflated in place by node's zlib, a stranger's inflater: a stream whose dictionary says
// /FlateDecode and has no /DecodeParms (image samples and a PNG's own data keep their bytes).
// The /Filter entry is dropped, so the text reads as `litryn compile --pdf-uncompressed` writes it
// apart from the lengths and cross-reference offsets.
import zlib from 'node:zlib';

const FILTER = '/Filter /FlateDecode ';

export function pdfText(bytes) {
    const text = Buffer.from(bytes).toString('latin1');
    let out = '';
    let at = 0;
    for (;;) {
        const begin = text.indexOf('stream\n', at);
        if (begin < 0) break;
        const end = text.indexOf('\nendstream', begin);
        if (end < 0) break;
        const dictionary = text.lastIndexOf(' 0 obj\n', begin);
        const head = text.slice(dictionary, begin);
        if (!head.includes(FILTER) || head.includes('/DecodeParms')) {
            out += text.slice(at, end);
        } else {
            const data = Buffer.from(text.slice(begin + 7, end), 'latin1');
            out += text.slice(at, dictionary) + head.replace(FILTER, '') + 'stream\n';
            out += zlib.inflateSync(data).toString('latin1');
        }
        out += '\nendstream';
        at = end + '\nendstream'.length;
    }
    return out + text.slice(at);
}
