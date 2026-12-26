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
// the packet itself, names units eligible for a load of changed runs.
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

    // Where the units of each run of lines start and end, the run's own and then one for each of
    // its lines, by what every page's own unit says of its runs, after the packet's two of identity
    // and texts; and every unit's key. An unfamiliar layout loads whole.
    const layoutOf = (pages, units) => {
        if (pages.length < 2 || pages[0].length < 160) return null;
        const view = (bytes) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        const count = Number(view(pages[0]).getBigUint64(64, true)),
            starts = [],
            ends = [];
        let unit = 2;
        for (let i = 0; i < count; ++i) {
            const page = pages[unit++];
            if (!page || page.length < 80) return null;
            const said = view(page),
                runs = said.getUint32(68, true),
                at = 80 + 20 * said.getUint32(72, true) + 8 * said.getUint32(76, true);
            if (at + 68 * runs !== page.length) return null;
            for (let k = 0; k < runs; ++k) {
                starts.push(unit);
                unit += 1 + said.getUint32(at + 68 * k + 8, true);
                ends.push(unit);
            }
        }
        return unit === pages.length ? { starts, ends, keys: units.map(({ key }) => key) } : null;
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
// For each run of lines the base's that has the very same units, or 0xffffffff. It is looked for
// where the last one was found, one run on (a page an edit puts in or takes away moves the rest
// alike), then by the keys of its own unit and its last line's.
window.litrynTakenRuns = ({ starts, ends, keys }, base) => {
    const taken = new Uint32Array(starts.length).fill(0xffffffff);
    const same = (run, was) => {
        const at = starts[run],
            from = base.starts[was],
            count = ends[run] - at;
        if (from === undefined || base.ends[was] - from !== count) return false;
        for (let i = 0; i < count; ++i) if (keys[at + i] !== base.keys[from + i]) return false;
        return true;
    };
    const name = (of, run) => `${of.keys[of.starts[run]]} ${of.keys[of.ends[run] - 1]}`;
    let shift = 0,
        index = null;
    for (let run = 0; run < starts.length; ++run) {
        let was = run + shift;
        if (!same(run, was)) {
            if (!index) index = new Map(base.starts.map((_, i) => [name(base, i), i]));
            was = index.get(name({ starts, ends, keys }, run));
            if (was === undefined || !same(run, was)) continue;
            shift = was - run;
        }
        taken[run] = was;
    }
    return taken;
};

// The packet without the units of the runs the reader has: only those proved present in the named
// generation may be left out. The packet's first two units and every page's own always travel.
window.litrynChangedPacket = ({ pages, layout }, base) => {
    const taken = window.litrynTakenRuns(layout, base);
    const units = [];
    let unit = 0;
    const upTo = (end) => {
        while (unit < end) units.push(pages[unit++]);
    };
    layout.starts.forEach((start, run) => {
        if (taken[run] === 0xffffffff) return;
        upTo(start);
        unit = layout.ends[run];
    });
    upTo(pages.length);
    return { units, taken };
};
