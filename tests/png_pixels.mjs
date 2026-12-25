// The pixels of a browser's screenshot, as the journeys that compare what pages show read them, and
// a picture of them written back for a person to look at.
import assert from 'node:assert/strict';
import zlib from 'node:zlib';

// An 8-bit RGB or RGBA PNG, not interlaced, as both browsers shoot: its pixels as RGB.
export function decodePng(buffer) {
    let at = 8,
        width = 0,
        height = 0,
        channels = 0;
    const data = [];
    while (at < buffer.length) {
        const length = buffer.readUInt32BE(at),
            name = buffer.toString('latin1', at + 4, at + 8),
            body = buffer.subarray(at + 8, at + 8 + length);
        if (name === 'IHDR') {
            [width, height] = [body.readUInt32BE(0), body.readUInt32BE(4)];
            assert(body[8] === 8 && [2, 6].includes(body[9]) && body[12] === 0, 'an 8-bit PNG');
            channels = body[9] === 6 ? 4 : 3;
        } else if (name === 'IDAT') data.push(body);
        else if (name === 'IEND') break;
        at += 12 + length;
    }
    const raw = zlib.inflateSync(Buffer.concat(data)),
        stride = width * channels,
        rgb = new Uint8Array(width * height * 3);
    let previous = new Uint8Array(stride),
        row = new Uint8Array(stride);
    for (let y = 0; y < height; y++) {
        const filter = raw[y * (stride + 1)],
            line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
        for (let i = 0; i < stride; i++) {
            const a = i >= channels ? row[i - channels] : 0,
                b = previous[i],
                c = i >= channels ? previous[i - channels] : 0;
            let p = 0;
            if (filter === 1) p = a;
            else if (filter === 2) p = b;
            else if (filter === 3) p = (a + b) >> 1;
            else if (filter === 4) {
                const e = a + b - c,
                    [ea, eb, ec] = [Math.abs(e - a), Math.abs(e - b), Math.abs(e - c)];
                p = ea <= eb && ea <= ec ? a : eb <= ec ? b : c;
            } else assert.equal(filter, 0, 'a PNG row filter');
            row[i] = (line[i] + p) & 255;
        }
        for (let x = 0; x < width; x++)
            for (let k = 0; k < 3; k++) rgb[(y * width + x) * 3 + k] = row[x * channels + k];
        [previous, row] = [row, previous];
    }
    return { width, height, rgb };
}

// `rgb`, `width` by `height`, as an 8-bit RGB PNG.
export function encodePng({ width, height, rgb }) {
    const raw = Buffer.alloc((width * 3 + 1) * height);
    for (let y = 0; y < height; y++)
        raw.set(rgb.subarray(y * width * 3, (y + 1) * width * 3), y * (width * 3 + 1) + 1);
    const chunk = (name, body) => {
        const head = Buffer.alloc(8),
            crc = Buffer.alloc(4);
        head.writeUInt32BE(body.length);
        head.write(name, 4, 'latin1');
        crc.writeUInt32BE(zlib.crc32(Buffer.concat([head.subarray(4), body])) >>> 0);
        return Buffer.concat([head, body, crc]);
    };
    const header = Buffer.alloc(13);
    header.writeUInt32BE(width, 0);
    header.writeUInt32BE(height, 4);
    header[8] = 8;
    header[9] = 2;
    return Buffer.concat([
        Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]),
        chunk('IHDR', header),
        chunk('IDAT', zlib.deflateSync(raw)),
        chunk('IEND', Buffer.alloc(0)),
    ]);
}
