'use strict';
// The packet's bytes: base64 text in a complete page, or the bytes themselves from sections.
window.litrynDecodePacket = (native) => {
    const fail = () => {
        throw Error('Invalid native packet encoding');
    };
    if (
        !native ||
        !['base64-v1', 'bytes-v1'].includes(native.packetEncoding) ||
        !Number.isSafeInteger(native.packetLength) ||
        native.packetLength <= 0
    )
        fail();
    const text = native.packet,
        size = native.packetLength;
    if (native.packetEncoding === 'bytes-v1') {
        if (
            !ArrayBuffer.isView(text) ||
            Object.prototype.toString.call(text) !== '[object Uint8Array]' ||
            text.length !== size
        )
            fail();
        return text;
    }
    if (typeof text !== 'string' || !text.length || text.length % 4) fail();
    const digit = (c) =>
        c >= 65 && c <= 90
            ? c - 65
            : c >= 97 && c <= 122
              ? c - 71
              : c >= 48 && c <= 57
                ? c + 4
                : c === 43
                  ? 62
                  : c === 47
                    ? 63
                    : -1;
    const padding = text.endsWith('==') ? 2 : text.endsWith('=') ? 1 : 0;
    const meaningful = text.length - padding;
    if (/[^A-Za-z0-9+/]/.test(text.slice(0, meaningful))) fail();
    if (padding && digit(text.charCodeAt(meaningful - 1)) & (padding === 2 ? 15 : 3)) fail();
    // The declared size is checked against the text before anything is decoded or allocated.
    if ((text.length / 4) * 3 - padding !== size) fail();
    let binary;
    try {
        binary = atob(text);
    } catch {
        fail();
    }
    if (binary.length !== size) fail();
    const out = new Uint8Array(size);
    for (let i = 0; i < size; i++) out[i] = binary.charCodeAt(i);
    return out;
};
// The sections reader has verified the units. Keep their byte views and
// keys together through installation. Only this object, never JSON from
// the packet itself, names units eligible for a changed-page load.
{
    class Packet {
        constructor({ packetUnits: units, packetLength: size }) {
            if (!Array.isArray(units) || !Number.isSafeInteger(size) || size <= 0)
                throw Error('Invalid native packet encoding');
            const pages = new Array(units.length);
            let remaining = size;
            for (let i = 0; i < units.length; ++i) {
                const unit = units[i];
                if (
                    typeof unit?.key !== 'string' ||
                    !ArrayBuffer.isView(unit.bytes) ||
                    unit.bytes.BYTES_PER_ELEMENT !== 1 ||
                    unit.bytes.length > remaining
                )
                    throw Error('Invalid native packet encoding');
                pages[i] = unit.bytes;
                remaining -= unit.bytes.length;
            }
            if (remaining) throw Error('Invalid native packet encoding');
            this.pages = pages;
            this.size = size;
            this.layout = layoutOf(pages, units);
        }
    }

    // Packet v19: head, components, then one head and one unit per line
    // of each page. An unfamiliar layout always loads the complete packet.
    const layoutOf = (pages, units) => {
        if (pages.length < 2 || pages[0].length < 152) return null;
        const view = (bytes) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        const count = Number(view(pages[0]).getBigUint64(64, true));
        if (count > pages.length - 2) return null;
        const heads = new Array(count),
            keys = new Array(pages.length - 2 - count);
        let unit = 2,
            line = 0;
        for (let i = 0; i < count; ++i) {
            const head = pages[unit];
            if (!head || head.length < 68) return null;
            const lines = view(head).getUint32(64, true);
            if (lines > keys.length - line) return null;
            heads[i] = unit++;
            for (let k = 0; k < lines; ++k) keys[line++] = units[unit++].key;
        }
        return unit === pages.length ? { heads, keys } : null;
    };
    window.litrynDecodedPages = (native) => new Packet(native);
    window.litrynReaderPacket = (native) => {
        if (native?.packet instanceof Packet) {
            if (native.packetEncoding !== 'bytes-v1' || native.packetLength !== native.packet.size)
                throw Error('Invalid native packet encoding');
            return native.packet;
        }
        const packet = window.litrynDecodePacket(native);
        return { pages: [packet], size: packet.length, layout: null };
    };
}
// For each line's unit key, the base line whose unit had it, or 0xffffffff. Lines are looked for
// where the last one was found, one line on (the lines an edit inserted or removed move the rest
// alike), then within a few lines of it; only when many are not found so is every base line
// indexed by key, and the lines not found before looked for again. A typed character's lines are found in step: nothing is indexed.
window.litrynReusedLines = (keys, baseKeys) => {
    const reused = new Uint32Array(keys.length),
        near = 64;
    const missed = [];
    let shift = 0,
        index = null;
    for (let i = 0; i < keys.length; i++) {
        const key = keys[i];
        let j = i + shift;
        if (baseKeys[j] !== key) {
            j = -1;
            if (index) j = index.get(key) ?? -1;
            else {
                for (let d = 1; d <= near && j < 0; d++)
                    if (baseKeys[i + shift + d] === key) j = i + shift + d;
                    else if (baseKeys[i + shift - d] === key) j = i + shift - d;
                if (j < 0 && missed.push(i) > near) {
                    index = new Map();
                    baseKeys.forEach((k, b) => index.has(k) || index.set(k, b));
                    for (const m of missed) reused[m] = index.get(keys[m]) ?? 0xffffffff;
                    j = index.get(key) ?? -1;
                }
            }
            if (j >= 0) shift = j - i;
        }
        reused[i] = j < 0 ? 0xffffffff : j;
    }
    return reused;
};

// Heads always travel. Only line bytes proved present in the named
// generation may be omitted. Page order and empty pages are preserved.
window.litrynChangedPacket = ({ pages, layout }, baseKeys) => {
    const { heads, keys } = layout;
    const reused = window.litrynReusedLines(keys, baseKeys);
    const units = [pages[0], pages[1]];
    let line = 0;
    for (let i = 0; i < heads.length; ++i) {
        const end = heads[i + 1] ?? pages.length;
        units.push(pages[heads[i]]);
        for (let k = heads[i] + 1; k < end; ++k)
            if (reused[line++] === 0xffffffff) units.push(pages[k]);
    }
    return { units, reused };
};
