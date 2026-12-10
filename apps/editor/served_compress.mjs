// One served file's compressed copies (apps/editor/served_form.mjs), made on a worker thread so a
// build compresses across cores: Brotli at quality 11 with a 16 MiB window, and gzip at level 9,
// each written beside every name the file is served under when it saves a twentieth or more. A
// copy an earlier build made for the same content-hashed name is taken instead of compressing
// again, once it decompresses to exactly these bytes.
import fs from 'node:fs/promises';
import zlib from 'node:zlib';
import { parentPort } from 'node:worker_threads';

const FORMS = {
    '.br': {
        compress: (bytes) =>
            zlib.brotliCompressSync(bytes, {
                params: {
                    [zlib.constants.BROTLI_PARAM_QUALITY]: 11,
                    [zlib.constants.BROTLI_PARAM_LGWIN]: 24,
                    [zlib.constants.BROTLI_PARAM_SIZE_HINT]: bytes.length,
                },
            }),
        decompress: zlib.brotliDecompressSync,
    },
    '.gz': { compress: (bytes) => zlib.gzipSync(bytes, { level: 9 }), decompress: zlib.gunzipSync },
};

// An earlier copy of this content, if one of `places` holds it and it is this content's.
async function earlier(bytes, places, decompress) {
    for (const place of places) {
        let copy;
        try {
            copy = await fs.readFile(place);
        } catch (error) {
            if (error.code === 'ENOENT') continue;
            throw error;
        }
        try {
            if (decompress(copy).equals(bytes)) return copy;
        } catch {
            // Not a copy of anything: compressed again below.
        }
    }
    return null;
}

/** `{ source, names, earlier: { '.br': [paths], '.gz': [paths] } }`: writes `name + suffix` for
 * each name and answers the suffixes written and how many were taken from earlier copies. */
async function compress({ source, names, earlier: places }) {
    const bytes = await fs.readFile(source);
    const written = [];
    let reused = 0;
    for (const [suffix, form] of Object.entries(FORMS)) {
        let copy = await earlier(bytes, places[suffix] ?? [], form.decompress);
        if (copy) reused++;
        else copy = form.compress(bytes);
        // A copy that saves less than a twentieth is not worth a second form.
        if (copy.length >= bytes.length * 0.95) continue;
        for (const name of names) await fs.writeFile(name + suffix, copy);
        written.push(suffix);
    }
    return { written, reused };
}

parentPort.on('message', (job) =>
    compress(job).then(
        (result) => parentPort.postMessage({ result }),
        (error) => parentPort.postMessage({ error: error.stack ?? String(error) }),
    ),
);
