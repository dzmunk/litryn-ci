// A PDF as text to search, every stream the writer compressed (OUTPUT "PDF output size")
// inflated in place by node's zlib, a stranger's inflater: a stream whose dictionary says
// /FlateDecode and has no /DecodeParms (image samples, a PNG's own data and the cross-reference
// stream keep their bytes). The /Filter entry is dropped, and each object stream (OUTPUT "PDF file
// structure") is replaced by its objects, each written `N 0 obj\n<value>endobj\n`, so the text
// reads as objects one after another.
import zlib from 'node:zlib';

const FILTER = '/Filter /FlateDecode ';

// An object stream's objects (ISO 32000-1 7.5.7), `head` its dictionary and `data` its decoded
// text: N pairs of object number and offset from /First, then the values.
function objectStreamMembers(head, data) {
    const count = Number(/\/N ([0-9]+)/.exec(head)[1]);
    const first = Number(/\/First ([0-9]+)/.exec(head)[1]);
    const pairs = data.slice(0, first).trim().split(/\s+/).map(Number);
    let out = '';
    for (let i = 0; i < count; i += 1) {
        const from = first + pairs[2 * i + 1];
        const to = i + 1 < count ? first + pairs[2 * i + 3] : data.length;
        out += `${pairs[2 * i]} 0 obj\n${data.slice(from, to)}endobj\n`;
    }
    return out;
}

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
        if (head.includes('/Type /ObjStm')) {
            const data = Buffer.from(text.slice(begin + 7, end), 'latin1');
            const members = head.includes(FILTER) ? zlib.inflateSync(data) : data;
            let object = dictionary;
            while (object > at && /[0-9]/.test(text[object - 1])) object -= 1;
            out += text.slice(at, object) + objectStreamMembers(head, members.toString('latin1'));
            at = end + '\nendstream\nendobj\n'.length;
            continue;
        }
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

// Each glyph a PDF's content streams show, in stream order (OUTPUT "PDF fonts"): its font
// resource, size, two-byte code, and the baseline it stands on (the text matrix's y moved by the
// rise, for an upright matrix). Font programs and image samples are skipped.
export function pdfGlyphs(bytes) {
    const text = pdfText(bytes);
    const glyphs = [];
    let at = 0;
    for (;;) {
        const begin = text.indexOf('stream\n', at);
        if (begin < 0) break;
        const end = text.indexOf('\nendstream', begin);
        if (end < 0) break;
        const head = text.slice(text.lastIndexOf(' 0 obj\n', begin), begin);
        at = end + '\nendstream'.length;
        if (/\/Length1 |\/CIDFontType0C|\/Subtype \/Image|\/CMapName/.test(head)) continue;
        let font = null;
        let size = 0;
        let matrix = [1, 0, 0, 1, 0, 0];
        let rise = 0;
        const body = text.slice(begin + 7, end);
        for (const [, op] of body.matchAll(
            /(\/[A-Za-z0-9]+ [-0-9.]+ Tf|(?:[-0-9.]+ ){6}Tm|[-0-9.]+ Ts|\[[^\]]*\]TJ)/g,
        )) {
            const words = op.split(' ');
            if (op.endsWith(' Tf')) {
                font = words[0].slice(1);
                size = Number(words[1]);
            } else if (op.endsWith(' Tm')) {
                matrix = words.slice(0, 6).map(Number);
                rise = 0;
            } else if (op.endsWith(' Ts')) {
                rise = Number(words[0]);
            } else {
                for (const [, hex] of op.matchAll(/<([0-9A-F]*)>/g)) {
                    for (let k = 0; k + 4 <= hex.length; k += 4) {
                        const code = parseInt(hex.slice(k, k + 4), 16);
                        glyphs.push({ font, size, code, y: matrix[5] + matrix[3] * rise });
                    }
                }
            }
        }
    }
    return glyphs;
}
