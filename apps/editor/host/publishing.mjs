// Read-only native source graph. These indices/quantities are not edit authority.
import { Buffer } from 'buffer';

// The options a style writes, each group in the engine's registry order (LANGUAGE §6).
import {
    RECORD,
    FRAME_FIELDS,
    PARAGRAPH_FIELDS,
    TEXT_PROPERTIES,
    BOX_PROPERTIES,
    OWNER_KINDS,
    NODE_KINDS,
    LAYER_KINDS,
    FITS,
    BLENDS,
    WRAPS,
    WRAP_SIDES,
    ARRANGES,
    LINE_HEADS,
    NUMBERING_STYLES,
    BREAKS,
} from './protocol_constants.mjs';

// The most columns a frame, a paginate, a span or a split holds: any count an unsigned 32-bit
// word holds, but its last (LANGUAGE §12 "Limits").
export const MOST_COLUMNS = 4294967294;
// The built-in colours (LANGUAGE §3 "Names"), in the order a box's paint numbers them.
export const BUILT_IN_PAINTS = [
    'black',
    'white',
    'paper',
    'registration',
    'red',
    'green',
    'blue',
    'cyan',
    'magenta',
    'yellow',
    'gray',
];
const NONE = (1n << 64n) - 1n;
const invalid = () => {
    throw Error('Invalid native publishing graph');
};
// \document(hyphenate-exceptions:) (LANGUAGE §6) as the graph keeps it: each language's tag,
// then its words, each ended by NUL, its list by an empty one.
const hyphenationExceptions = (listed) => {
    const parts = listed.split('\0'),
        out = [];
    for (let at = 0; at < parts.length - 1; ) {
        const language = parts[at++],
            words = [];
        if (!language) invalid();
        while (at < parts.length - 1 && parts[at]) words.push(parts[at++]);
        if (parts[at++] !== '' || at > parts.length - 1) invalid();
        out.push({ language, words });
    }
    if (parts.at(-1) !== '') invalid();
    return out;
};

// What a graph was read from, which the next one of its document is read beside: its bytes, and
// where the rows of each table stand in them.
const READ = Symbol('read');
// Reads a graph. One `base` was read before of the same document gives each table whose bytes are
// its own, the counts alike, as it is: the same array, so a reader sees what did not change.
export function decodePublishing(given, sourceLength, base = null) {
    // Its own, for the read after it: the reply it came in goes.
    const bytes = Buffer.from(given);
    if (bytes.length < RECORD.publishing_header) invalid();
    const word = (at) => {
        if (at + 8 > bytes.length) invalid();
        return bytes.readBigUInt64BE(at);
    };
    // Page numbers and occurrences are 32-bit (LITRYN_PUBLISHING_PAGE_NUMBERS).
    const PAGE_NUMBERS = 0xffffffff;
    const bounded = (at, max) => {
        const value = word(at);
        if (value > BigInt(max)) invalid();
        return Number(value);
    };
    // No count has a ceiling (DEVELOPMENT "No artificial limits"): each is bounded by the reply's length, which keeps
    // the exact length check below within safe integers, and that check proves them all.
    const count = (at) => bounded(at, bytes.length);
    const outcome = bounded(8, 7),
        pages = count(32),
        stories = count(40),
        sourceFrames = count(48),
        styles = count(56),
        furniture = count(64),
        instances = count(72),
        graphics = count(80),
        images = count(88),
        flows = count(96),
        frames = sourceFrames + count(104),
        owners = count(112),
        nodes = count(120),
        layers = count(128),
        shapes = count(136),
        values = count(144),
        bindings = count(152),
        fonts = count(160);
    const origin = { start: bounded(16, sourceLength), length: bounded(24, sourceLength) };
    if (
        word(0) !== 1n ||
        origin.start + origin.length > sourceLength ||
        bytes.length <
            RECORD.publishing_header +
                pages * (RECORD.publishing_page + 24) +
                stories * (RECORD.publishing_story + 8) +
                frames * (RECORD.publishing_frame + 8) +
                flows * (RECORD.publishing_flow + 8) +
                styles * (RECORD.publishing_style + 16) +
                furniture * 8 +
                instances * RECORD.publishing_instance +
                graphics * (RECORD.publishing_graphic + 16) +
                images * (RECORD.publishing_image + 8) +
                owners * (RECORD.publishing_owner + 8) +
                nodes * (RECORD.publishing_node + 32) +
                layers * RECORD.publishing_layer +
                shapes * 8 +
                fonts * (RECORD.publishing_font + 8) +
                values * (RECORD.publishing_value + 16) +
                bindings * (RECORD.publishing_binding + 8) +
                (outcome === 0 ? 32 + 80 : 0) ||
        (outcome !== 0 &&
            (pages ||
                stories ||
                frames ||
                styles ||
                flows ||
                furniture ||
                instances ||
                graphics ||
                images ||
                owners ||
                nodes ||
                layers ||
                shapes ||
                fonts ||
                values ||
                bindings))
    )
        invalid();
    // A record is its names, then its words. A name (EDITOR_APP "Names") is its byte length,
    // then its bytes, none zero, zero-padded to a multiple of eight; reading one moves past it.
    const takeName = () => {
        const length = bounded(at, bytes.length),
            end = at + 8 + length,
            padded = end + ((8 - (length % 8)) % 8);
        if (padded > bytes.length) invalid();
        const raw = bytes.subarray(at + 8, end);
        if (raw.includes(0) || bytes.subarray(end, padded).some((n) => n !== 0)) invalid();
        at = padded;
        return raw.toString('utf8');
    };
    // The blank page before a root spread, `@blankN`, a name no source can spell.
    const blankId = (name) => {
        if (!/^@blank[1-9][0-9]*$/.test(name)) invalid();
        return name;
    };
    const id = (name, generated = false, qualified = false, unnamed = false, own = false) => {
        if (!name) invalid();
        // Generated pages and frames: occurrence N of flow F, written @F/N; an id-less flow's F
        // is its `@paginateN`.
        if (generated) {
            const match =
                /^@(@paginate[1-9][0-9]*|[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)\/([1-9][0-9]*)$/.exec(
                    name,
                );
            if (!match) invalid();
            return name;
        }
        // A `for:` style with no name of its own: `#N`, or `library.#N` from a library; the
        // document's style, `\document`'s own options, is `#document`.
        if (unnamed && /^(?:[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*\.)?#[0-9]+$/.test(name))
            return name;
        if (unnamed && name === '#document') return name;
        // A frame's own text is the story `@` and its frame's id.
        const bare = own && name[0] === '@' ? name.slice(1) : name;
        // A frame holding its own text, a paginate or a page with no id is `@frameN`,
        // `@paginateN` or `@pageN`, a name no source can spell (an id-less paginate's text is
        // `@@paginateN`).
        // An artwork no declaration names, a one-off mask or a shape in text, is `@artworkN`; one
        // holding a header's or footer's text `@headerN` or `@footerN`.
        if (/^@(?:frame|paginate|page|artwork|header|footer)[1-9][0-9]*$/.test(bare)) return name;
        if (
            !(
                qualified
                    ? /^[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*(?:\.[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)?$/
                    : /^[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*$/
            ).test(bare) ||
            bare.includes('--') ||
            ['none', 'auto', 'true', 'false'].includes(bare)
        )
            invalid();
        return name;
    };
    // A flow body's object on one occurrence: @F/N/id, derived from its declared row.
    const placedId = (name) =>
        /^@[A-Za-z_][A-Za-z_0-9-]*\/[1-9][0-9]*\/[A-Za-z_][A-Za-z_0-9-]*$/.test(name)
            ? name
            : id(name);
    const optionalId = (name, qualified = false) => (name ? id(name, false, qualified) : '');
    // A graphic or image may have no id (LANGUAGE): it is empty, and the node's `#N` names it.
    const optionalPlaced = (name) => (name ? placedId(name) : '');
    const lengths = new Map();
    const quantity = (at, signed = false) => {
        const numerator = word(at),
            denominator = word(at + 8),
            negative = bounded(at + 16, 1) === 1;
        if (
            (negative && !signed) ||
            !denominator ||
            (!numerator && (denominator !== 1n || negative))
        )
            invalid();
        // A paginate's pages repeat the same few lengths: each is proved and spelled once.
        const key = `${numerator}/${denominator}${negative ? '-' : ''}`;
        let value = lengths.get(key);
        if (!value) {
            let a = numerator,
                b = denominator;
            while (b) [a, b] = [b, a % b];
            if (a !== 1n) invalid();
            value = { numerator: String(numerator), denominator: String(denominator), negative };
            lengths.set(key, value);
        }
        return value;
    };
    const index = (at, count, nullable = false) => {
        if (nullable && word(at) === NONE) return null;
        if (word(at) >= BigInt(count)) invalid();
        return Number(word(at));
    };
    let at = RECORD.publishing_header;
    const counted = (b) => b.subarray(32, RECORD.publishing_header);
    const last = base?.[READ],
        before = last && counted(last.bytes).equals(counted(bytes)) ? last : null,
        tables = {};
    // A record names rows of other tables by their places, so its rows stand only with every
    // count alike.
    const table = (name, read) => {
        const from = at,
            was = before?.tables[name];
        if (was?.equals(bytes.subarray(at, at + was.length))) {
            result[name] = base[name];
            at += was.length;
        } else read();
        tables[name] = bytes.subarray(from, at);
    };
    const result = {
        version: 1,
        outcome,
        origin,
        pages: [],
        stories: [],
        frames: [],
        flows: [],
        styles: [],
        furniture: [],
        instances: [],
        graphics: [],
        images: [],
        owners: [],
        nodes: [],
        layers: [],
        shapes: [],
        fonts: [],
        values: [],
        bindings: [],
        inputs: [],
        margins: [],
        useArguments: [],
    };
    table('pages', () => {
        for (let i = 0; i < pages; i++, at += RECORD.publishing_page) {
            // Its id, its label and its producer's format's prefix, each whole however long.
            const name = takeName(),
                label = takeName(),
                prefix = takeName();
            const sequence = index(at + 96, flows, true),
                occurrence = bounded(at + 104, PAGE_NUMBERS);
            if ((sequence === null) !== (occurrence === 0)) invalid();
            // A page written in a paginate's text names it (1 + index) and whether it paints that
            // paginate's decorations; a generated page is neither. The last word is reserved zero.
            const written = bounded(at + 48, flows),
                inherits = bounded(at + 56, 1) === 1;
            if ((sequence !== null && written) || (inherits && !written)) invalid();
            // Its side, then what a break made of it: opened by a `break-before` page
            // break, or a blank page a side break (a generated page) or a spread (no flow) inserted;
            // bit 16 a page of a spread, bit 17 its first; bits 24 to 27 and 28 to 31 the header and
            // the footer it shows: the level writing it (document, the paginate it is written in, its
            // owner) and its slot, zero where none writes one.
            const sided = bounded(at + 64, 0xff0302ff),
                side = [null, 'left', 'right'][sided & 0xff],
                opening = [null, 'opened', 'blank'][(sided >> 8) & 0xff],
                spread = sided & 0x20000 ? 'first' : sided & 0x10000 ? 'next' : null;
            if (
                (sided & 0xff) > 2 ||
                ((sided >> 8) & 0xff) > 2 ||
                (sided & 0x30000) === 0x20000 ||
                (opening === 'opened' && sequence === null) ||
                sided & 0xfc0000
            )
                invalid();
            const shown = (v) =>
                v
                    ? {
                          level: ['document', 'paginate', 'owner'][Math.floor((v - 1) / 5)],
                          slot: (v - 1) % 5,
                      }
                    : null;
            // Its producer's numbering as written (LANGUAGE §7): a style, or a format of a prefix and
            // a style, and start: (zero for none).
            const written_style = bounded(at + 112, 15),
                style = written_style & 7;
            if (prefix && !(written_style & 8)) invalid();
            const styles = NUMBERING_STYLES;
            const marks = {
                arabic: '',
                roman: ':i',
                'upper-roman': ':I',
                alpha: ':a',
                'upper-alpha': ':A',
                symbols: ':*',
            };
            const numbering =
                written_style & 8 ? `${prefix}{n${marks[styles[style]] ?? ''}}` : styles[style];
            result.pages.push({
                id:
                    opening === 'blank' && sequence === null
                        ? blankId(name)
                        : id(name, sequence !== null),
                width: quantity(at),
                height: quantity(at + 24),
                bleed: [72, 128, 152, 176].map((k) => quantity(at + k)),
                slug: [200, 224, 248, 272].map((k) => quantity(at + k)),
                margins: [296, 320, 344, 368].map((k) => quantity(at + k)),
                flow: sequence,
                occurrence,
                written: written ? written - 1 : null,
                inherits,
                side,
                opening,
                spread,
                shows: { header: shown((sided >>> 24) & 0xf), footer: shown(sided >>> 28) },
                label,
                numbering,
                start: bounded(at + 120, 4294967295) || null,
            });
        }
    });
    table('stories', () => {
        for (let i = 0; i < stories; i++, at += RECORD.publishing_story) {
            const name = takeName();
            result.stories.push({
                id: id(name, false, false, false, true),
                firstFrame: index(at, frames, true),
                style: index(at + 8, styles, true),
                flow: index(at + 16, flows, true),
            });
        }
    });
    table('frames', () => {
        for (let i = 0; i < frames; i++, at += RECORD.publishing_frame) {
            const name = takeName();
            const columns = bounded(at + 24, MOST_COLUMNS);
            const generated = bounded(at + 256, 1) === 1;
            const sequence = index(at + 264, flows, true),
                occurrence = bounded(at + 272, PAGE_NUMBERS);
            if (!columns || generated !== i >= sourceFrames || (generated && sequence === null))
                invalid();
            // Bit 0 column-balance, bit 1 wrap-ignore; bits 8 to 15 its shape (5 and 6 text on a path), 16 to 47 a
            // declared outline's place, 48 a path read backwards, 49 and 50 its path-align, 51 to 53
            // its path-effect, 54 and 55 its vertical-align, 56 to 58 its first-baseline,
            // whose length follows the bounds' start; 59 and 60 its grow (1 down,
            // 2 up; its height, and with up its y, derived from its text), 61 a width derived so.
            const shaping = word(at + 288);
            const shapeKind = Number((shaping >> 8n) & 0xffn);
            const pathBottom = ((shaping >> 48n) & 1n) === 1n;
            const pathAlign = Number((shaping >> 49n) & 3n),
                pathEffect = Number((shaping >> 51n) & 7n);
            if (
                (!shapeKind && (word(at + 296) || word(at + 304))) ||
                shaping >> 62n ||
                ((shaping >> 59n) & 3n) > 2n ||
                (shaping >> 59n !== 0n && (shapeKind !== 0 || generated)) ||
                ((shaping >> 56n) & 7n) > 4n ||
                pathEffect > 4 ||
                (shaping & 0xffn) > 3n ||
                shapeKind > 6 ||
                ((pathBottom || pathAlign || pathEffect) && shapeKind < 5)
            )
                invalid();
            result.frames.push({
                generated,
                flow: sequence,
                occurrence,
                id: id(name, generated),
                page: index(at, pages),
                story: index(at + 8, stories),
                next: index(at + 16, frames, true),
                columns,
                columnBalance: (shaping & 1n) === 1n,
                wrapIgnore: (shaping & 2n) !== 0n,
                verticalAlign: ['top', 'center', 'bottom', 'justify'][
                    Number((shaping >> 54n) & 3n)
                ],
                firstBaseline: ['ascent', 'cap-height', 'x-height', 'leading', 'length'][
                    Number((shaping >> 56n) & 7n)
                ],
                firstBaselineLength: quantity(at + 312),
                grow: [null, 'down', 'up'][Number((shaping >> 59n) & 3n)],
                wide: ((shaping >> 61n) & 1n) === 1n,
                frameShape: shapeKind
                    ? {
                          kind: ['ellipse', 'rectangle', 'named', 'other', 'along', 'along-other'][
                              shapeKind - 1
                          ],
                          outline:
                              shapeKind === 3 || shapeKind === 5
                                  ? Number((shaping >> 16n) & 0xffffffffn)
                                  : null,
                          bottom: pathBottom,
                          align: ['baseline', 'center', 'ascender', 'descender'][pathAlign],
                          effect: ['rainbow', 'skew', 'ribbon', 'stair', 'gravity'][pathEffect],
                          // Its bounds' start from its origin, Q31.32 inches: its box stands there.
                          offset: [
                              BigInt.asIntN(64, word(at + 296)).toString(),
                              BigInt.asIntN(64, word(at + 304)).toString(),
                          ],
                      }
                    : null,
                paint: bounded(at + 32, 0xffffffff),
                node: index(at + 280, nodes, true),
                // In the order of FRAME_FIELDS; x and y may be negative, as any object's.
                lengths: Array.from({ length: FRAME_FIELDS.length }, (_, j) =>
                    quantity(at + 40 + j * 24, j < 2),
                ),
            });
        }
    });
    table('flows', () => {
        for (let i = 0; i < flows; i++, at += RECORD.publishing_flow) {
            const name = takeName();
            const word64 = (k) => at + 168 + k * 8;
            const columns = bounded(word64(0), MOST_COLUMNS);
            if (!columns) invalid();
            result.flows.push({
                id: id(name),
                lengths: Array.from({ length: 7 }, (_, j) => quantity(at + j * 24)),
                columns,
                columnBalance: bounded(word64(5), 1) === 1,
                story: index(word64(1), stories),
                minimum: bounded(word64(2), 1),
                occurrences: bounded(word64(3), PAGE_NUMBERS),
                firstPage: index(word64(4), pages, true),
                bleed: [0, 1, 2, 3].map((k) => quantity(at + 216 + k * 24)),
            });
        }
    });
    // A style's `for:` selector, or null: the command it styles and the options naming it, its
    // level among its words and its kind among its names.
    const selector = (at, kind) => {
        const raw = bytes.subarray(at, at + 16),
            end = raw.indexOf(0) < 0 ? 16 : raw.indexOf(0);
        if (raw.subarray(end).some((n) => n !== 0)) invalid();
        const command = String.fromCharCode(...raw.subarray(0, end));
        const level = bounded(at + 16, 6);
        if (!command) {
            if (level || kind) invalid();
            return null;
        }
        if (!/^[a-z][a-z-]*$/.test(command) || (kind && !/^[a-z][a-z-]*$/.test(kind))) invalid();
        return { command, level: level || null, kind: kind || null };
    };
    // What a style writes, as written: each option's value's span in the source, by the option's
    // name (LANGUAGE §6), for its paragraph fields, character properties and paragraph box in
    // their LITRYN_PUBLISHING_* and LITRYN_PRESENTATION_* order; empty for a library's or another
    // file's.
    const written = (at, groups) => {
        const spans = {};
        const external = [];
        let k = at + 8;
        for (const [names, mask] of groups)
            names.forEach((name, bit) => {
                const start = bounded(k, sourceLength),
                    length = bounded(k + 8, sourceLength);
                k += 16;
                if (!(mask & (1 << bit))) {
                    if (start || length) invalid();
                } else if (start + length > sourceLength) invalid();
                else if (length) spans[name] = { start, length };
                else external.push(name);
            });
        return { written: spans, ...(external.length ? { external } : {}) };
    };
    table('styles', () => {
        for (let i = 0; i < styles; i++, at += RECORD.publishing_style) {
            // Its names: its id and its `for:` selector's kind.
            const name = takeName(),
                kind = takeName();
            // Bit k for each paragraph field the style writes, LITRYN_PUBLISHING_* order.
            const specified = bounded(at + 8, 2 ** PARAGRAPH_FIELDS.length - 1);
            // A relative leading (LANGUAGE §6) is 0/1 with sign word 2: its em is written in Source.
            const lengths = Array.from({ length: 3 }, (_, field) =>
                field === 0 &&
                word(at + 16 + 16) === 2n &&
                word(at + 16) === 0n &&
                word(at + 16 + 8) === 1n
                    ? { numerator: '0', denominator: '1', negative: false, relative: true }
                    : quantity(at + 16 + field * 24),
            );
            const transition = bounded(at + 88, BREAKS.length - 1);
            const keepWithNext = bounded(at + 96, 2 ** 32 - 1);
            const orphans = bounded(at + 104, 8);
            const widows = bounded(at + 112, 8);
            // Its paragraph box (LANGUAGE §6): the properties it sets, bit k for property k.
            const box = bounded(at + 144, 2 ** BOX_PROPERTIES.length - 1);
            if (
                lengths.some((v, field) => !(specified & (1 << field)) && v.numerator !== '0') ||
                (specified & 1 && lengths[0].numerator === '0' && !lengths[0].relative) ||
                (!(specified & 1) && lengths[0].relative) ||
                (!(specified & 8) && transition) ||
                (!(specified & 16) && keepWithNext) ||
                (!(specified & 32) && orphans) ||
                (!(specified & 64) && widows)
            )
                invalid();
            const styleId = id(name, false, true, true);
            const symbols = bounded(at + RECORD.publishing_style - 24, sourceLength);
            const start = bounded(at + RECORD.publishing_style - 16, sourceLength);
            const length = bounded(at + RECORD.publishing_style - 8, sourceLength);
            if (
                start + length > sourceLength ||
                (!length && start) ||
                (length && styleId.includes('.')) ||
                (symbols && (!length || styleId.includes('#')))
            )
                invalid();
            result.styles.push({
                id: styleId,
                ...(length ? { declaration: { start, length } } : {}),
                ...(symbols ? { nameReferences: symbols - 1 } : {}),
                base: index(at, styles, true),
                paragraph: {
                    specified,
                    lengths,
                    breakBefore: BREAKS[transition],
                    keepWithNext,
                    orphans,
                    widows,
                },
                for: selector(at + 120, kind),
                box: BOX_PROPERTIES.filter((_, k) => box & (1 << k)),
                ...written(at + 152, [
                    [PARAGRAPH_FIELDS, specified],
                    [TEXT_PROPERTIES, bounded(at + 152, 2 ** TEXT_PROPERTIES.length - 1)],
                    [BOX_PROPERTIES, box],
                ]),
            });
        }
    });
    // A chain of any length and no cycle: each style is walked once, marked with the walk that
    // reached it first, so a walk meeting its own mark has closed a circle.
    const walk = new Array(styles).fill(0);
    for (let i = 0; i < styles; i++) {
        let style = i;
        while (style !== null && !walk[style]) {
            walk[style] = i + 1;
            style = result.styles[style].base;
        }
        if (style !== null && walk[style] === i + 1) invalid();
    }
    for (const objects of [
        result.pages,
        result.stories,
        result.frames,
        result.styles,
        result.flows,
    ])
        if (new Set(objects.map((item) => item.id)).size !== objects.length) invalid();
    // Each artwork's repeated text is its name alone; a library's: `house.mark`.
    table('furniture', () => {
        for (let i = 0; i < furniture; i++)
            result.furniture.push({ id: id(takeName(), false, true) });
    });
    // One repeated text per artwork use on a page, written in it or as a decoration.
    table('instances', () => {
        for (let i = 0; i < instances; i++, at += RECORD.publishing_instance) {
            const page = index(at, pages),
                item = index(at + 8, furniture);
            const lengths = Array.from({ length: 4 }, (_, field) => quantity(at + 16 + 24 * field));
            if (lengths[2].numerator === '0' || lengths[3].numerator === '0') invalid();
            result.instances.push({
                page,
                item,
                lengths,
                paint: bounded(at + 112, 0xffffffff),
            });
        }
    });
    // A paint as a field shows it: none, one not written as a name, or a built-in or shared name.
    const nodePaint = (at) => {
        const n = bounded(at, 1 + BUILT_IN_PAINTS.length + values);
        return n === 0
            ? { kind: 'none' }
            : n === 1
              ? { kind: 'written' }
              : n < 2 + BUILT_IN_PAINTS.length
                ? { kind: 'named', name: BUILT_IN_PAINTS[n - 2] }
                : { kind: 'named', value: n - 2 - BUILT_IN_PAINTS.length };
    };
    // A drawn shape's stroke (LANGUAGE §5): whether it paints, how it is written (none, a
    // paint, a record, a line's name or by edge), its width, and its parts' words; its dash as
    // the editor's presets name it, `custom` for any other pattern.
    const graphicStroke = (at, line) => {
        const painted = bounded(at + 192, 1) === 1,
            form = ['none', 'paint', 'record', 'named', 'edges'][bounded(at + 200, 4)],
            width = quantity(at + 208),
            parts = word(at + 232),
            part = (k, words) => {
                const n = Number((parts >> BigInt(8 * k)) & 0xffn);
                if (n >= words.length) invalid();
                return words[n];
            };
        if (parts >> 48n || width.numerator === '0' || (line && !painted && form === 'none'))
            invalid();
        const heads = LINE_HEADS;
        // Its paint and colour (a line's are the shape's own, `fill` and `rgb`), and whether the
        // shape writes that paint and the width, or they are the default line's or a style's.
        const said = bounded(at + 272, 0x7ffffff);
        const stroke = {
            painted,
            form,
            width,
            paint: nodePaint(at + 264),
            rgb: [(said >> 16) & 255, (said >> 8) & 255, said & 255],
            paintWritten: !!(said & (line ? 1 << 24 : 1 << 25)),
            widthWritten: !!(said & (1 << 26)),
            cap: part(0, ['butt', 'round', 'square']),
            join: part(1, ['miter', 'round', 'bevel']),
            position: part(2, ['center', 'inside', 'outside']),
            start: part(3, heads),
            end: part(4, heads),
            dash: part(5, ['solid', 'dashed', 'dotted', 'custom']),
        };
        if (line && (stroke.position !== 'center' || stroke.paint.kind !== 'none')) invalid();
        if (!line && painted !== (stroke.paint.kind !== 'none')) invalid();
        return stroke;
    };
    // Print colour (LANGUAGE §5): which paints overprint, its fill's ink space (a line's
    // stroke's), and a CMYK ink's shares in hundredths of a percent.
    const graphicInk = (at) => {
        const word0 = word(at + 240),
            channels = word(at + 248),
            bits = Number(word0 & 0xffn),
            space = Number((word0 >> 8n) & 0xffn);
        if (bits > 3 || space > 5 || word0 >> 16n) invalid();
        const cmyk = [48n, 32n, 16n, 0n].map((shift) => Number((channels >> shift) & 0xffffn));
        if (cmyk.some((v) => v > (space === 3 ? 25500 : 10000))) invalid();
        return {
            overprint: ['none', 'fill', 'stroke', 'both'][bits],
            ink: ['rgb', 'gray', 'cmyk', 'lab', 'spot', 'registration'][space],
            cmyk: space === 2 ? cmyk : null,
        };
    };
    const POSITIONS = [
        'top-left',
        'top',
        'top-right',
        'left',
        'center',
        'right',
        'bottom-left',
        'bottom',
        'bottom-right',
    ];
    const LABEL_SIDES = ['top', 'bottom', 'left', 'right', 'center'];
    // How a line goes that is tied to objects, turns or has a label (LANGUAGE §5), behind its
    // shape's row: its ends' objects and points, its turns, and where its label stands.
    const graphicLine = () => {
        const names = [takeName(), takeName()],
            flags = word(at),
            bit = (k) => ((flags >> BigInt(k)) & 1n) === 1n,
            byte = (k) => Number((flags >> BigInt(k)) & 0xffn),
            side = byte(8);
        const end = (k) => {
            const point = byte(16 + 8 * k);
            if (point > POSITIONS.length || (point && !names[k])) invalid();
            return names[k] ? { object: names[k], point: POSITIONS[point - 1] ?? '' } : null;
        };
        if (flags >> 32n || byte(0) > 63 || side > LABEL_SIDES.length) invalid();
        if ((bit(3) && !bit(2)) || (bit(4) && !bit(3))) invalid();
        const row = {
            from: end(0),
            to: end(1),
            route: bit(0) ? 'elbow' : 'straight',
            routeStyled: bit(5),
            turnAt: bit(1) ? quantity(at + 8) : null,
            corner: quantity(at + 32),
            label: bit(2)
                ? {
                      at: bit(3) && !bit(4) ? quantity(at + 56) : null,
                      share: bit(4)
                          ? { numerator: String(word(at + 56)), denominator: String(word(at + 64)) }
                          : null,
                      side: LABEL_SIDES[side - 1] ?? '',
                  }
                : null,
        };
        if (bit(4) && row.label.share.denominator === '0') invalid();
        at += RECORD.publishing_line;
        return row;
    };
    table('graphics', () => {
        for (let i = 0; i < graphics; ++i) {
            // Its kind is 0 rectangle, 1 line, 2 ellipse, 3 path. A path's extent is its outline's, as
            // a drawn outline's is: a declared one, drawn by its name, or a union, intersection or
            // subtraction written in place. Its names: its id, if it has one, and the declared outline
            // it draws.
            const name = optionalPlaced(takeName()),
                outlineName = optionalId(takeName(), true),
                page = index(at, pages),
                kind = bounded(at + 8, 3),
                line = kind === 1,
                path = kind === 3;
            const shaped = bounded(at + 176, 1) === 1,
                outlined = bounded(at + 184, 4);
            if (path ? !shaped || outlined : shaped ? kind || !outlined : outlined) invalid();
            if ((outlined === 1) !== Boolean(outlineName)) invalid();
            const lengths = Array.from({ length: 5 }, (_, j) =>
                quantity(at + 16 + 24 * j, j < 2 || (line && j < 4)),
            );
            if (line) {
                if (
                    lengths[4].numerator === '0' ||
                    (lengths[2].numerator === '0' && lengths[3].numerator === '0')
                )
                    invalid();
            } else if (
                // A shape's extent comes from its derived rings; its row holds only the placement.
                (!shaped && (lengths[2].numerator === '0' || lengths[3].numerator === '0')) ||
                lengths[4].numerator !== '0'
            )
                invalid();
            result.graphics.push({
                id: name,
                page,
                shape: line
                    ? 'line'
                    : kind === 2
                      ? 'ellipse'
                      : path
                        ? 'path'
                        : shaped
                          ? 'shape'
                          : 'rectangle',
                // What it draws, for Layers: the declared outline's name, or the operation.
                outline:
                    outlined === 1
                        ? outlineName
                        : (['', '', 'union', 'intersect', 'subtract'][outlined] ?? ''),
                lengths,
                rgb: Array.from({ length: 3 }, (_, j) => bounded(at + 136 + 8 * j, 255)),
                paint: bounded(at + 160, 0xffffffff),
                node: index(at + 168, nodes),
                // What `rgb` holds, a fill or a line's stroke, and whether the shape writes it.
                fill: nodePaint(at + 256),
                fillWritten: !!(bounded(at + 272, 0x7ffffff) & (1 << 24)),
                stroke: graphicStroke(at, line),
                ...graphicInk(at),
            });
            const ends = bounded(at + 280, line ? 1 : 0);
            at += RECORD.publishing_graphic;
            if (ends) result.graphics.at(-1).line = graphicLine();
        }
    });
    table('images', () => {
        for (let i = 0; i < images; ++i) {
            const name = optionalPlaced(takeName()),
                page = index(at, pages);
            // At most one of width and height is written; neither is the natural size. An unwritten
            // one is null, and its bytes are zero.
            const flags = bounded(at + 144, 0x302);
            const specified = flags & 0xff;
            const axes = word(at + 368);
            if (specified > 2 || (!(flags & 0x100) && axes !== 0n)) invalid();
            const lengths = Array.from({ length: 4 }, (_, j) => {
                if (j < 2 || specified & (j === 2 ? 1 : 2)) {
                    const q = quantity(at + 40 + 24 * j, j < 2);
                    if (j >= 2 && q.numerator === '0') invalid();
                    return q;
                }
                if (bytes.subarray(at + 40 + 24 * j, at + 64 + 24 * j).some((n) => n !== 0))
                    invalid();
                return null;
            });
            // Where the image tools act: the group holding it alone (parent), that group when a crop
            // or fit may edit it in place (group), and in crop space the window and the image's
            // rectangle, exactly.
            const group = index(at + 136, nodes, true),
                parent = index(at + 152, nodes, true);
            if (group !== null && group !== parent) invalid();
            result.images.push({
                id: name,
                page,
                digest: bytes.subarray(at + 8, at + 40).toString('hex'),
                lengths,
                group,
                parent,
                window: Array.from({ length: 4 }, (_, j) => quantity(at + 176 + 24 * j, true)),
                placed: Array.from({ length: 4 }, (_, j) => quantity(at + 272 + 24 * j, true)),
                ...(flags & 0x100
                    ? { ppi: [Number(axes >> 32n), Number(axes & 0xffffffffn)] }
                    : {}),
                paint: bounded(at + 160, 0xffffffff),
                node: index(at + 168, nodes),
            });
            at += RECORD.publishing_image;
            if (flags & 0x200) result.images[i].alt = takeName();
        }
    });
    // Frames, graphics and images share their names, each its own; most objects have none.
    const objects = [...result.graphics, ...result.images].filter((object) => object.id);
    const names = new Set(objects.length ? result.frames.map((frame) => frame.id) : []);
    for (const object of objects) {
        if (names.has(object.id)) invalid();
        names.add(object.id);
    }
    // The ordered page tree, and each resolved page's flattened paint order.
    const PAGE_KEYS = ['all', 'first', 'rest', 'side'];
    table('owners', () => {
        for (let i = 0; i < owners; ++i, at += RECORD.publishing_owner) {
            const name = takeName();
            const word64 = (k) => at + k * 8;
            const kind = OWNER_KINDS[bounded(word64(0), OWNER_KINDS.length - 1)];
            const first = bounded(word64(2), nodes),
                end = bounded(word64(3), nodes);
            if (first > end) invalid();
            result.owners.push({
                kind,
                // A spread's own children: @spreadN; a library's artwork: `house.mark`.
                id: id(name, false, true, false, true),
                flow: index(word64(1), flows, true),
                first,
                end,
                reveal: {
                    start: bounded(word64(4), sourceLength),
                    length: bounded(word64(5), sourceLength),
                },
            });
        }
    });
    // A box's stroke by edge (LANGUAGE §12), top, right, bottom and left: how each edge is
    // written, its paint, and its width when it paints; null when its stroke is not by edge.
    const nodeEdges = (at) => {
        const edges = ['top', 'right', 'bottom', 'left'].map((edge, k) => {
            const base = at + 632 + 40 * k,
                form = ['none', 'paint', 'record', 'named'][bounded(base, 3)],
                paint = nodePaint(base + 8),
                painted = paint.kind !== 'none';
            // A width is there exactly when the edge paints; an edge not written paints nothing.
            if (painted !== (word(base + 24) !== 0n) || (form === 'none' && painted)) invalid();
            return { edge, form, paint, width: painted ? quantity(base + 16) : null };
        });
        return edges.some((e) => e.form !== 'none') ? edges : null;
    };
    const nodeBox = (at, kind) => {
        const stroked = word(at + 560) !== 0n,
            strokeForm = ['none', 'paint', 'record', 'named', 'edges'][bounded(at + 568, 4)],
            corner = ['none', 'length', 'record'][bounded(at + 600, 2)],
            edges = nodeEdges(at);
        // Only a frame carries its paint; a stroke's width is there when it is painted; a
        // frame's edges are there exactly when its stroke is by edge.
        if (
            (kind !== 'frame' && (word(at + 552) || stroked || word(at + 568))) ||
            (stroked && word(at + 584) === 0n) ||
            (kind === 'frame' && (strokeForm === 'edges') !== (edges !== null))
        )
            invalid();
        // Its four corners, top-left at 608 and the others from 832, when a
        // corner is written; at 904 each part it takes from its object style: its fill, its
        // stroke's paint and width, each edge's paint, each edge's width, each corner.
        const styled = word(at + 904);
        if (
            styled >= 1n << 15n ||
            (corner === 'none' && bytes.subarray(at + 832, at + 904).some((n) => n !== 0))
        )
            invalid();
        const radii =
            corner === 'none'
                ? null
                : [quantity(at + 608), quantity(at + 832), quantity(at + 856), quantity(at + 880)];
        return {
            fill: nodePaint(at + 552),
            stroke: nodePaint(at + 560),
            strokeForm,
            strokeWidth: word(at + 584) === 0n ? null : quantity(at + 576),
            corner,
            radius: radii ? radii[0] : null,
            radii,
            fromStyle: {
                fill: (styled & 1n) !== 0n,
                paint: (styled & 2n) !== 0n,
                width: (styled & 4n) !== 0n,
                edgePaint: [0, 1, 2, 3].map((k) => ((styled >> BigInt(3 + k)) & 1n) !== 0n),
                edgeWidth: [0, 1, 2, 3].map((k) => ((styled >> BigInt(7 + k)) & 1n) !== 0n),
                corners: [0, 1, 2, 3].map((k) => ((styled >> BigInt(11 + k)) & 1n) !== 0n),
            },
            edges,
        };
    };
    table('nodes', () => {
        for (let i = 0; i < nodes; ++i, at += RECORD.publishing_node) {
            // Its names: its id, its clip's and its mask's, its document layer's, on a top-level row
            // when the document declares layers, and its text wrap's gap as an option writes it.
            const name = takeName(),
                clipName = takeName(),
                maskName = takeName(),
                layerName = takeName(),
                wrapGap = takeName();
            const word64 = (k) => at + k * 8;
            const end = bounded(word64(3), nodes),
                depth = bounded(word64(4), 16);
            if (end <= i) invalid();
            const kind = NODE_KINDS[bounded(word64(0), NODE_KINDS.length - 1)];
            // Bits 0 to 7 say which effects it has, bits 8 to 12 its blend mode (zero for normal),
            // bits 13 and 14 a shadow and a glow, bit 15 a feather (its length at 776).
            // The high bits hold the row of the object's own style plus one.
            const encoded = word(at + 64);
            const own = Number(encoded >> 16n);
            if (
                own > styles ||
                (own && (kind === 'text' || (kind === 'instance' && !(encoded & 128n))))
            )
                invalid();
            const flags = Number(encoded & 0xffffn),
                blend = (flags >> 8) & 31;
            if (blend >= BLENDS.length) invalid();
            // A group's shadow or glow, 112 bytes each from 552: paint 0xRRGGBB, offset x and y,
            // blur and opacity, merged over the defaults; zero where it has none.
            // A group's feather: a positive length at 776, exactly when bit 15 says so.
            const feather = () => {
                const n = word(at + 776),
                    d = word(at + 784);
                if (!(flags & (1 << 15))) {
                    if (kind === 'group' && (n || d)) invalid();
                    return null;
                }
                if (kind !== 'group' || !n || !d) invalid();
                let a = n,
                    b = d;
                while (b) [a, b] = [b, a % b];
                if (a !== 1n) invalid();
                return { numerator: String(n), denominator: String(d), negative: false };
            };
            const shade = (which) => {
                const base = at + 552 + 112 * which;
                if (!(flags & (1 << (13 + which)))) {
                    if (kind === 'group' && bytes.subarray(base, base + 112).some((n) => n !== 0))
                        invalid();
                    return null;
                }
                if (kind !== 'group' || word(base + 64) === 0n || word(base + 88) === 0n) invalid();
                const rgb = bounded(base, 0xffffff);
                return {
                    paint: [rgb >> 16, (rgb >> 8) & 255, rgb & 255],
                    offset: [quantity(base + 8, true), quantity(base + 32, true)],
                    blur: quantity(base + 56),
                    opacity: quantity(base + 80),
                };
            };
            // Its text wrap at 792: whether text can follow its outline in bit 0, its kind from bit 16
            // and its side from bit 24; its gap is its name. A frame wraps nothing.
            const textWrap = () => {
                const w = word(at + 792),
                    wrap = Number((w >> 16n) & 0xffn),
                    side = Number(w >> 24n);
                if (
                    (w & 0xfffen) !== 0n ||
                    wrap >= WRAPS.length ||
                    side >= WRAP_SIDES.length ||
                    (kind === 'frame' && w !== 0n)
                )
                    invalid();
                return {
                    wrap: WRAPS[wrap],
                    wrapSide: WRAP_SIDES[side],
                    wrapGap,
                    wrapOutline: (w & 1n) !== 0n,
                };
            };
            // A group has no corners. Here it carries the two signed skew angles in
            // degrees, both absent or both present, including an explicit zero.
            let skew = null;
            if (kind === 'group' && bytes.subarray(at + 832, at + 880).some((n) => n !== 0)) {
                skew = [quantity(at + 832, true), quantity(at + 856, true)];
                if (
                    flags & 64 ||
                    skew.some((q) => BigInt(q.numerator) >= 90n * BigInt(q.denominator))
                )
                    invalid();
            }
            // Only a box carries corners and what it takes from its style.
            if (
                kind !== 'frame' &&
                kind !== 'graphic' &&
                bytes.subarray(at + (kind === 'group' ? 880 : 832), at + 912).some((n) => n !== 0)
            )
                invalid();
            // How a group arranges its children (LANGUAGE §5): at 800 its kind in
            // bits 0 and 1, bit 2 a grid counted by rows, bit 3 a node an arrangement moves, a
            // grid's count from bit 16; its gap at 808 when it arranges.
            const arranging = word(at + 800),
                arrange = Number(arranging & 3n),
                count = Number(arranging >> 16n);
            if (
                (arranging & 0xfff0n) !== 0n ||
                count > 65535 ||
                (arrange !== 0 && kind !== 'group') ||
                (arrange === 3) !== (count !== 0) ||
                ((arranging & 4n) !== 0n && arrange !== 3) ||
                (arrange === 0 && bytes.subarray(at + 808, at + 832).some((n) => n !== 0))
            )
                invalid();
            const ratio = (slot, signed = false) => {
                const base = at + 224 + slot * 24;
                return word(base + 8) === 0n ? null : quantity(base, signed);
            };
            result.nodes.push({
                ...(own ? { ownStyle: own - 1 } : {}),
                id: optionalId(name),
                kind,
                effects: {
                    position: (flags & 1) !== 0,
                    rotation: (flags & 2) !== 0,
                    scale: (flags & 4) !== 0,
                    clip: (flags & 8) !== 0,
                    mask: (flags & 16) !== 0,
                    opacity: (flags & 32) !== 0,
                    matrix: (flags & 64) !== 0,
                    blend: blend !== 0,
                    shadow: (flags & (1 << 13)) !== 0,
                    glow: (flags & (1 << 14)) !== 0,
                    feather: (flags & (1 << 15)) !== 0,
                },
                // On a non-printing document layer: shown in the editor, never output.
                nonPrinting: (bounded(at + 72, 3) & 1) === 1,
                ...(bounded(at + 72, kind === 'frame' || kind === 'text' ? 3 : 1) & 2
                    ? { label: true }
                    : {}),
                ...(kind === 'instance'
                    ? { artwork: Number(word(at + 416)), use: (flags & 128) !== 0 }
                    : {}),
                // The pages a decoration is on: every one, or by its key.
                on: PAGE_KEYS[bounded(at + 424, 3)],
                // Its document layer, on a top-level row when the document declares layers.
                layer: layerName ? id(layerName) : null,
                // Local to page coordinates, Q31.32: a, b, c, d, e, f. For display and for mapping a
                // gesture to an exact local delta; nothing here grants an edit.
                world: Array.from({ length: 6 }, (_, j) =>
                    String(BigInt.asIntN(64, word(at + 80 + j * 8))),
                ),
                // Its children's coordinates to the page: world, then a group's fit.
                content: Array.from({ length: 6 }, (_, j) =>
                    String(BigInt.asIntN(64, word(at + 432 + j * 8))),
                ),
                // A visual object's authored values, for its inspector.
                ...(kind === 'instance' ||
                kind === 'group' ||
                kind === 'frame' ||
                kind === 'graphic' ||
                kind === 'image'
                    ? {
                          values: {
                              position:
                                  flags & 1
                                      ? [quantity(at + 128, true), quantity(at + 152, true)]
                                      : null,
                              origin:
                                  word(at + 184) !== 0n
                                      ? [quantity(at + 176, true), quantity(at + 200, true)]
                                      : null,
                              rotation: flags & 2 ? ratio(0, true) : null,
                              skew,
                              scale: flags & 4 ? [ratio(1, true), ratio(2, true)] : null,
                              opacity: flags & 32 ? ratio(3) : null,
                              clipId: optionalId(clipName, true),
                              maskId: optionalId(maskName),
                              clipRect:
                                  flags & 8 && word(at + 328) !== 0n
                                      ? Array.from({ length: 4 }, (_, j) =>
                                            quantity(at + 320 + 24 * j, j < 2),
                                        )
                                      : null,
                              // A group's box, how its children fit it, and `clip: bounds`.
                              box:
                                  word(at + 488) !== 0n
                                      ? [quantity(at + 480), quantity(at + 504)]
                                      : null,
                              fit: FITS[bounded(at + 528, FITS.length - 1)],
                              contentAlign: POSITIONS[bounded(at + 536, 8)],
                              clipBounds: bounded(at + 544, 2) === 1,
                              // `clip: outline`: its children's combined outline.
                              clipOutline: bounded(at + 544, 2) === 2,
                              blend: BLENDS[blend],
                              // Its shadow and glow, each part as merged (LANGUAGE §5).
                              shadow: kind === 'group' ? shade(0) : null,
                              glow: kind === 'group' ? shade(1) : null,
                              feather: kind === 'group' ? feather() : null,
                              ...textWrap(),
                              // Its arrangement: none, row, column or grid; a grid's
                              // columns or rows; the gap. `arranged`: an arrangement moves it.
                              arrange: ARRANGES[arrange],
                              columns: arrange === 3 && !(arranging & 4n) ? count : null,
                              rows: arrange === 3 && arranging & 4n ? count : null,
                              gap: arrange ? quantity(at + 808) : null,
                              arranged: (arranging & 8n) !== 0n,
                          },
                      }
                    : {}),
                // A frame's own paint and a frame's or rectangle's corner (LANGUAGE §5): each
                // paint none, written but not as a name, a built-in colour, or a shared value by its
                // row; the stroke's form and width; the corner's form and its one length.
                ...(kind === 'frame' || kind === 'graphic' ? { box: nodeBox(at, kind) } : {}),
                owner: index(word64(1), owners),
                parent: index(word64(2), nodes, true),
                end,
                depth,
                leaves: bounded(word64(5), bytes.length),
                reveal: {
                    start: bounded(word64(6), sourceLength),
                    length: bounded(word64(7), sourceLength),
                },
            });
        }
    });
    // An image's parent is the group above its node, holding it alone.
    for (const image of result.images)
        if (
            image.parent !== null &&
            (result.nodes[image.node].parent !== image.parent ||
                result.nodes[image.parent].kind !== 'group' ||
                result.nodes[image.parent].end !== image.node + 1)
        )
            invalid();
    table('layers', () => {
        for (let i = 0; i < layers; ++i, at += RECORD.publishing_layer) {
            // Bits 8 up: one more than the document layer of an artwork's part, zero for all of it.
            const kindWord = word(at + 32);
            if (
                (kindWord & 0xffn) >= BigInt(LAYER_KINDS.length) ||
                kindWord >> 8n > BigInt(Number.MAX_SAFE_INTEGER)
            )
                invalid();
            const kind = LAYER_KINDS[Number(kindWord & 0xffn)],
                part = Number(kindWord >> 8n);
            if (part && kind !== 'instance' && kind !== 'item') invalid();
            const tables = {
                frame: frames,
                region: frames,
                graphic: graphics,
                image: images,
                item: instances,
            };
            const object = word(at + 24) === NONE ? null : index(at + 24, tables[kind] ?? 0);
            if ((object === null) !== (kind === 'group' || kind === 'instance')) invalid();
            result.layers.push({
                page: index(at, pages),
                owner: index(at + 8, owners),
                node: index(at + 16, nodes, true),
                object,
                kind,
                depth: bounded(at + 40, 17),
                paint: bounded(at + 48, 0xffffffff),
                source: word(at + 56) === NONE ? null : bounded(at + 56, bytes.length),
                part: part ? part - 1 : null,
            });
        }
    });
    // A declared outline is its name alone, or a library's qualified name (`house.lens`).
    table('shapes', () => {
        for (let i = 0; i < shapes; ++i) result.shapes.push({ id: id(takeName(), false, true) });
    });
    // Text an explanation shows: never parsed back, and never authority for an edit.
    const shown = (from, size) => {
        const raw = bytes.subarray(from, from + size),
            end = raw.indexOf(0);
        return raw.subarray(0, end < 0 ? size : end).toString('utf8');
    };
    table('fonts', () => {
        for (let i = 0; i < fonts; ++i, at += RECORD.publishing_font) {
            const family = takeName();
            result.fonts.push({
                family,
                face: ['regular', 'bold', 'italic', 'bold-italic'][bounded(at, 3)],
            });
        }
    });
    table('values', () => {
        for (let i = 0; i < values; ++i, at += RECORD.publishing_value) {
            // Its name and what it spells, whole.
            const name = takeName(),
                spelled = takeName();
            result.values.push({
                id: id(name, false, true),
                start: bounded(at, sourceLength),
                length: bounded(at + 8, sourceLength),
                readers: bounded(at + 16, bytes.length),
                spelled,
                expression: shown(at + 24, 128),
            });
        }
    });
    table('bindings', () => {
        for (let i = 0; i < bindings; ++i, at += RECORD.publishing_binding) {
            // Its name: the object holding the field, empty for none.
            const owner = takeName();
            // A field computed by a value function's call reads no shared value: -1.
            const value = word(at + 48) === 0xffffffffffffffffn ? -1 : bounded(at + 48, values);
            if (value === values) invalid();
            result.bindings.push({
                owner,
                field: shown(at, 32),
                start: bounded(at + 32, sourceLength),
                length: bounded(at + 40, sourceLength),
                value,
                spelled: shown(at + 56, 64),
            });
        }
    });
    // A ready graph ends with the document's identity, its CMYK profile's path and its
    // hyphenation exceptions: six lengths, then each value's bytes padded to eight; then its
    // layers, bottom first: their count, then each one's name and its word, 1 when it is
    // non-printing; then its baseline grid and the size a page writing none takes.
    result.documentLayers = [];
    if (outcome === 0) {
        const lengths = [0, 1, 2, 3, 4, 5].map((k) => bounded(at + k * 8, bytes.length));
        at += 48;
        const [title, author, description, keywords, cmykProfile, listed] = lengths.map(
            (length) => {
                if (at + length > bytes.length) invalid();
                const value = bytes.subarray(at, at + length).toString('utf8');
                at += length + ((8 - (length % 8)) % 8);
                return value;
            },
        );
        result.identity = {
            title,
            author,
            description,
            keywords,
            cmykProfile,
            exceptions: hyphenationExceptions(listed),
        };
        if (at + 8 > bytes.length) invalid();
        // Each layer takes at least its word and its name's length.
        const documentLayers = bounded(at, Math.floor((bytes.length - at - 8) / 16));
        at += 8;
        for (let k = 0; k < documentLayers; ++k) {
            const name = id(takeName());
            if (at + 8 > bytes.length) invalid();
            result.documentLayers.push({ name, nonPrinting: bounded(at, 1) === 1 });
            at += 8;
        }
        for (const layer of result.layers)
            if (layer.part !== null && layer.part >= documentLayers) invalid();
        // The baseline grid: its increment and start in inches, exact (a zero increment: none).
        if (at + 32 > bytes.length) invalid();
        const exact = (o) => {
            const numerator = word(o),
                denominator = word(o + 8);
            if (!denominator || (!numerator && denominator !== 1n)) invalid();
            return { numerator: numerator.toString(), denominator: denominator.toString() };
        };
        result.baselineGrid = { increment: exact(at), start: exact(at + 16) };
        at += 32;
        // The size a paginate or page writing none takes: its width and height in inches, exact
        // and positive.
        if (at + 32 > bytes.length) invalid();
        result.pageSize = { width: exact(at), height: exact(at + 16) };
        if (result.pageSize.width.numerator === '0' || result.pageSize.height.numerator === '0')
            invalid();
        at += 32;
        // The paper's colour: its name when it is one, set, and 0xRRGGBB.
        const name = takeName();
        if (bounded(at, 1) === 1) result.paper = { rgb: bounded(at + 8, 0xffffff), name };
        else if (bounded(at + 8, 0) !== 0 || name) invalid();
        at += 16;
        // An editing control's text: UTF-8 up to its first zero, zero after it.
        const editable = (from, size) => {
            const raw = bytes.subarray(from, from + size),
                end = raw.indexOf(0);
            if (end < 0 || raw.subarray(end).some((n) => n !== 0)) invalid();
            return raw.subarray(0, end).toString('utf8');
        };
        // Then artworks' inputs (LANGUAGE §12 "Inputs"): their count and the count of values
        // uses give them; each input's name, then its declared artwork, kind and default as written
        // (the type a required one names), empty when it does not fit.
        if (at + 16 > bytes.length) invalid();
        const inputs = bounded(at, bytes.length),
            useArguments = bounded(at + 8, bytes.length);
        at += 16;
        if (
            at +
                inputs * (8 + RECORD.publishing_input) +
                useArguments * RECORD.publishing_argument >
            bytes.length
        )
            invalid();
        for (let i = 0; i < inputs; ++i, at += RECORD.publishing_input) {
            const name = takeName();
            const owner = index(at, result.owners.length),
                flags = word(at + 8);
            if (
                result.owners[owner].kind !== 'artwork' ||
                (flags & ~0x1ffn) !== 0n ||
                (flags & 0xffn) > 11n
            )
                invalid();
            result.inputs.push({
                owner,
                id: id(name),
                kind: [
                    'length',
                    'color',
                    'paint',
                    'string',
                    'list',
                    'choice',
                    'angle',
                    'percentage',
                    'number',
                    'integer',
                    'boolean',
                    'geometry',
                ][Number(flags & 0xffn)],
                required: (flags & 0x100n) !== 0n,
                text: editable(at + 16, 128),
            });
        }
        // What each use gives its artwork's inputs: the use's node, the input, the value's bytes in
        // source and the text an editing control shows, empty when it does not fit.
        for (let i = 0; i < useArguments; ++i, at += RECORD.publishing_argument) {
            const node = index(at, result.nodes.length),
                input = index(at + 8, result.inputs.length),
                start = bounded(at + 16, sourceLength),
                length = bounded(at + 24, sourceLength);
            const use = result.nodes[node];
            if (
                use.kind !== 'instance' ||
                !use.use ||
                result.inputs[input].owner !== use.artwork ||
                start + length > sourceLength
            )
                invalid();
            result.useArguments.push({ node, input, start, length, text: editable(at + 32, 128) });
        }
        // Each header and footer written (LANGUAGE "Headers and footers"): its owner (the
        // document, a paginate or a page) and field, the value's bytes, then by slot (the value,
        // first, left, right, rest) its kind and its text's bytes between the braces.
        if (at + 8 > bytes.length) invalid();
        const margins = bounded(at, bytes.length);
        at += 8;
        if (at + margins * (RECORD.publishing_margin + 40) > bytes.length) invalid();
        const span = (from) => {
            const start = bounded(from, sourceLength),
                length = bounded(from + 8, sourceLength);
            if (start + length > sourceLength) invalid();
            return { start, length };
        };
        for (let i = 0; i < margins; ++i) {
            const owner = bounded(at, 2),
                index = bounded(at + 8, owner === 1 ? flows : owner === 2 ? pages : 0);
            if ((owner === 1 && index >= flows) || (owner === 2 && index >= pages)) invalid();
            const slots = [];
            for (let k = 0; k < 5; ++k)
                slots.push({
                    kind: ['unset', 'none', 'text', 'other'][bounded(at + 40 + 24 * k, 3)],
                    ...span(at + 48 + 24 * k),
                    text: '',
                });
            const margin = {
                owner: ['document', 'flow', 'page'][owner],
                index,
                field: ['header', 'footer'][bounded(at + 16, 1)],
                ...span(at + 24),
                slots,
            };
            at += RECORD.publishing_margin;
            // Then each slot's text as written, empty for another.
            for (const slot of slots) {
                slot.text = takeName();
                if (slot.kind !== 'text' && slot.text) invalid();
            }
            result.margins.push(margin);
        }
    }
    if (at !== bytes.length) invalid();
    const seen = new Set();
    for (const [story, value] of result.stories.entries()) {
        for (let frame = value.firstFrame; frame !== null; frame = result.frames[frame].next) {
            if (seen.has(frame) || result.frames[frame].story !== story) invalid();
            seen.add(frame);
        }
    }
    if (seen.size !== frames) invalid();
    Object.defineProperty(result, READ, { value: { bytes, tables } });
    return result;
}
