// Read-only native source graph. These indices/quantities are not edit authority.
import { RECORD } from './protocol_constants.mjs';
const NONE = (1n << 64n) - 1n;
const invalid = () => {
    throw Error('Invalid native publishing graph');
};
export function decodePublishing(bytes, sourceLength) {
    if (bytes.length < RECORD.publishing_header) invalid();
    const word = (at) => bytes.readBigUInt64BE(at);
    // Page numbers and occurrences are 32-bit (LITRYN_PUBLISHING_PAGE_NUMBERS).
    const PAGE_NUMBERS = 0xffffffff;
    const bounded = (at, max) => {
        const value = word(at);
        if (value > BigInt(max)) invalid();
        return Number(value);
    };
    // No count has a ceiling (ROADMAP D11): each is bounded by the reply's length, which keeps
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
                pages * RECORD.publishing_page +
                stories * RECORD.publishing_story +
                frames * RECORD.publishing_frame +
                flows * RECORD.publishing_flow +
                styles * RECORD.publishing_style +
                furniture * RECORD.publishing_furniture +
                instances * RECORD.publishing_instance +
                graphics * RECORD.publishing_graphic +
                images * RECORD.publishing_image +
                owners * RECORD.publishing_owner +
                nodes * RECORD.publishing_node +
                layers * RECORD.publishing_layer +
                shapes * RECORD.publishing_shape +
                fonts * RECORD.publishing_font +
                values * RECORD.publishing_value +
                bindings * RECORD.publishing_binding +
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
    // The blank page before a root spread, `@blankN`, a name no source can spell.
    const blankId = (at) => {
        const raw = bytes.subarray(at, at + 64),
            end = raw.indexOf(0);
        const name = String.fromCharCode(...raw.subarray(0, end < 0 ? 0 : end));
        if (
            end < 1 ||
            raw.subarray(end).some((n) => n !== 0) ||
            !/^@blank[1-9][0-9]{0,5}$/.test(name)
        )
            invalid();
        return name;
    };
    const id = (at, generated = false, qualified = false, unnamed = false, own = false) => {
        const raw = bytes.subarray(at, at + 64),
            end = raw.indexOf(0);
        if (end < 1 || raw.subarray(end).some((n) => n !== 0)) invalid();
        const name = String.fromCharCode(...raw.subarray(0, end));
        // Generated pages and frames: occurrence N of flow F, written @F/N; an id-less flow's F
        // is its `@paginateN`.
        if (generated) {
            const match =
                /^@(@paginate[1-9][0-9]{0,5}|[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*)\/([1-9][0-9]{0,3})$/.exec(
                    name,
                );
            if (!match) invalid();
            return name;
        }
        // A `for:` style with no name of its own: `#N`, or `library.#N` from a library.
        if (unnamed && /^(?:[A-Za-z][A-Za-z0-9]*(?:-[A-Za-z0-9]+)*\.)?#[0-9]{1,6}$/.test(name))
            return name;
        // A frame's own text is the story `@` and its frame's id.
        const bare = own && name[0] === '@' ? name.slice(1) : name;
        // A frame holding its own text, a paginate or a page with no id is `@frameN`,
        // `@paginateN` or `@pageN`, a name no source can spell (an id-less paginate's text is
        // `@@paginateN`).
        if (/^@(?:frame|paginate|page)[1-9][0-9]{0,5}$/.test(bare)) return name;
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
    const placedId = (at) => {
        const raw = bytes.subarray(at, at + 64),
            end = raw.indexOf(0);
        if (end < 1 || raw.subarray(end).some((n) => n !== 0)) invalid();
        const name = String.fromCharCode(...raw.subarray(0, end));
        return /^@[A-Za-z_][A-Za-z_0-9-]*\/[1-9][0-9]{0,3}\/[A-Za-z_][A-Za-z_0-9-]*$/.test(name)
            ? name
            : id(at);
    };
    const optionalId = (at, qualified = false) => (bytes[at] === 0 ? '' : id(at, false, qualified));
    // A graphic or image may have no id (LANGUAGE_12): it is empty, and the node's `#N` names it.
    const optionalPlaced = (at) => {
        if (bytes[at] !== 0) return placedId(at);
        if (bytes.subarray(at, at + 64).some((n) => n !== 0)) invalid();
        return '';
    };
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
        let a = numerator,
            b = denominator;
        while (b) [a, b] = [b, a % b];
        if (a !== 1n) invalid();
        return { numerator: String(numerator), denominator: String(denominator), negative };
    };
    const index = (at, count, nullable = false) => {
        if (nullable && word(at) === NONE) return null;
        if (word(at) >= BigInt(count)) invalid();
        return Number(word(at));
    };
    let at = RECORD.publishing_header;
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
        useArguments: [],
    };
    for (let i = 0; i < pages; i++, at += RECORD.publishing_page) {
        const sequence = index(at + 160, flows, true),
            occurrence = bounded(at + 168, PAGE_NUMBERS);
        if ((sequence === null) !== (occurrence === 0)) invalid();
        // A page written in a paginate's text names it (1 + index) and whether it paints that
        // paginate's decorations; a generated page is neither. The last word is reserved zero.
        const written = bounded(at + 112, flows),
            inherits = bounded(at + 120, 1) === 1;
        if ((sequence !== null && written) || (inherits && !written)) invalid();
        // Its side, then what a break made of it (protocol 116): opened by a `break-before` page
        // break, or a blank page a side break (a generated page) or a spread (no flow) inserted;
        // bit 16 a page of a spread, bit 17 its first.
        const sided = bounded(at + 128, 0x302ff),
            side = [null, 'left', 'right'][sided & 0xff],
            opening = [null, 'opened', 'blank'][(sided >> 8) & 0xff],
            spread = sided & 0x20000 ? 'first' : sided & 0x10000 ? 'next' : null;
        if (
            (sided & 0xff) > 2 ||
            ((sided >> 8) & 0xff) > 2 ||
            (sided & 0x30000) === 0x20000 ||
            (opening === 'opened' && sequence === null)
        )
            invalid();
        // Its label, then its producer's numbering as written (LANGUAGE_12 §7): a style, or a
        // format of a prefix and a style, and start: (zero for none).
        const utf8 = (from, size) => {
            const end = bytes.indexOf(0, from);
            return bytes
                .subarray(from, end < 0 || end > from + size ? from + size : end)
                .toString('utf8');
        };
        const written_style = bounded(at + 240, 15),
            style = written_style & 7;
        const styles = [
            null,
            'arabic',
            'roman',
            'upper-roman',
            'alpha',
            'upper-alpha',
            'symbols',
            'none',
        ];
        const marks = {
            arabic: '',
            roman: ':i',
            'upper-roman': ':I',
            alpha: ':a',
            'upper-alpha': ':A',
            symbols: ':*',
        };
        const numbering =
            written_style & 8
                ? `${utf8(at + 256, 48)}{n${marks[styles[style]] ?? ''}}`
                : styles[style];
        result.pages.push({
            id: opening === 'blank' && sequence === null ? blankId(at) : id(at, sequence !== null),
            width: quantity(at + 64),
            height: quantity(at + 88),
            bleed: [136, 304, 328, 352].map((k) => quantity(at + k)),
            slug: [376, 400, 424, 448].map((k) => quantity(at + k)),
            flow: sequence,
            occurrence,
            written: written ? written - 1 : null,
            inherits,
            side,
            opening,
            spread,
            label: utf8(at + 176, 64),
            numbering,
            start: bounded(at + 248, 99999) || null,
        });
    }
    for (let i = 0; i < stories; i++, at += RECORD.publishing_story)
        result.stories.push({
            id: id(at, false, false, false, true),
            firstFrame: index(at + 64, frames, true),
            composer: bounded(at + 72, 1) ? 'line' : 'paragraph',
            style: index(at + 80, styles, true),
            flow: index(at + 88, flows, true),
        });
    for (let i = 0; i < frames; i++, at += RECORD.publishing_frame) {
        const columns = bounded(at + 88, 16);
        const generated = bounded(at + 248, 1) === 1;
        const sequence = index(at + 256, flows, true),
            occurrence = bounded(at + 264, PAGE_NUMBERS);
        if (!columns || generated !== i >= sourceFrames || (generated && sequence === null))
            invalid();
        // Bit 0 column-balance; bits 8 to 15 its shape (5 and 6 text on a path), 16 to 47 a
        // declared outline's place, 48 a path read backwards, 49 and 50 its path-align, 51 to 53
        // its path-effect, 54 and 55 its vertical-align, 56 to 58 its first-baseline (protocol
        // 113), whose length follows the bounds' start; 59 and 60 its grow (protocol 124: 1 down,
        // 2 up; its height, and with up its y, derived from its text).
        const shaping = word(at + 280);
        const shapeKind = Number((shaping >> 8n) & 0xffn);
        const pathBottom = ((shaping >> 48n) & 1n) === 1n;
        const pathAlign = Number((shaping >> 49n) & 3n),
            pathEffect = Number((shaping >> 51n) & 7n);
        if (
            (!shapeKind && (word(at + 288) || word(at + 296))) ||
            shaping >> 61n ||
            ((shaping >> 59n) & 3n) > 2n ||
            (((shaping >> 59n) & 3n) !== 0n && (shapeKind !== 0 || generated)) ||
            ((shaping >> 56n) & 7n) > 4n ||
            pathEffect > 4 ||
            (shaping & 0xffn) > 1n ||
            shapeKind > 6 ||
            ((pathBottom || pathAlign || pathEffect) && shapeKind < 5)
        )
            invalid();
        result.frames.push({
            generated,
            flow: sequence,
            occurrence,
            id: id(at, generated),
            page: index(at + 64, pages),
            story: index(at + 72, stories),
            next: index(at + 80, frames, true),
            columns,
            columnBalance: (shaping & 1n) === 1n,
            verticalAlign: ['top', 'center', 'bottom', 'justify'][Number((shaping >> 54n) & 3n)],
            firstBaseline: ['ascent', 'cap-height', 'x-height', 'leading', 'length'][
                Number((shaping >> 56n) & 7n)
            ],
            firstBaselineLength: quantity(at + 304),
            grow: [null, 'down', 'up'][Number((shaping >> 59n) & 3n)],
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
                          BigInt.asIntN(64, word(at + 288)).toString(),
                          BigInt.asIntN(64, word(at + 296)).toString(),
                      ],
                  }
                : null,
            paint: bounded(at + 96, 65535),
            node: index(at + 272, nodes, true),
            lengths: Array.from({ length: 6 }, (_, j) => quantity(at + 104 + j * 24)),
        });
    }
    for (let i = 0; i < flows; i++, at += RECORD.publishing_flow) {
        const word64 = (k) => at + 232 + k * 8;
        const columns = bounded(word64(0), 16);
        if (!columns) invalid();
        result.flows.push({
            id: id(at),
            lengths: Array.from({ length: 7 }, (_, j) => quantity(at + 64 + j * 24)),
            columns,
            columnBalance: bounded(word64(5), 1) === 1,
            story: index(word64(1), stories),
            minimum: bounded(word64(2), 1),
            occurrences: bounded(word64(3), PAGE_NUMBERS),
            firstPage: index(word64(4), pages, true),
            bleed: [0, 1, 2, 3].map((k) => quantity(at + 280 + k * 24)),
        });
    }
    // A style's `for:` selector, or null: the command it styles and the options naming it.
    const selector = (at) => {
        const raw = bytes.subarray(at, at + 16),
            end = raw.indexOf(0) < 0 ? 16 : raw.indexOf(0);
        if (raw.subarray(end).some((n) => n !== 0)) invalid();
        const command = String.fromCharCode(...raw.subarray(0, end));
        const level = bounded(at + 16, 6);
        const kindRaw = bytes.subarray(at + 24, at + 88),
            kindEnd = kindRaw.indexOf(0) < 0 ? 64 : kindRaw.indexOf(0);
        if (kindRaw.subarray(kindEnd).some((n) => n !== 0)) invalid();
        const kind = String.fromCharCode(...kindRaw.subarray(0, kindEnd));
        if (!command) {
            if (level || kind) invalid();
            return null;
        }
        if (!/^[a-z][a-z-]*$/.test(command) || (kind && !/^[a-z][a-z-]*$/.test(kind))) invalid();
        return { command, level: level || null, kind: kind || null };
    };
    for (let i = 0; i < styles; i++, at += RECORD.publishing_style) {
        // Bit k for each paragraph field the style writes, LITRYN_PUBLISHING_* order: twenty-one.
        const specified = bounded(at + 72, (1 << 21) - 1);
        const lengths = Array.from({ length: 3 }, (_, field) => quantity(at + 80 + field * 24));
        const line = bounded(at + 152, 1) === 1;
        const transition = bounded(at + 160, 5);
        const keepWithNext = bounded(at + 168, 1) === 1;
        const orphans = bounded(at + 176, 8);
        const widows = bounded(at + 184, 8);
        // Its paragraph box (LANGUAGE_12 §6): the properties it sets, bit k for property k.
        const box = bounded(at + 280, 31);
        if (
            lengths.some((v, field) => !(specified & (1 << field)) && v.numerator !== '0') ||
            (specified & 1 && lengths[0].numerator === '0') ||
            (!(specified & 8) && line) ||
            (!(specified & 16) && transition) ||
            (!(specified & 32) && keepWithNext) ||
            (!(specified & 64) && orphans) ||
            (!(specified & 128) && widows)
        )
            invalid();
        result.styles.push({
            id: id(at, false, true, true),
            base: index(at + 64, styles, true),
            paragraph: {
                specified,
                lengths,
                composer: line ? 'line' : 'paragraph',
                breakBefore: ['none', 'column', 'frame', 'page', 'left', 'right'][transition],
                keepWithNext,
                orphans,
                widows,
            },
            for: selector(at + 192),
            box: ['fill', 'stroke', 'corner', 'inset', 'box-width'].filter(
                (_, k) => box & (1 << k),
            ),
        });
    }
    for (let i = 0; i < styles; i++) {
        const visited = new Set();
        for (let style = i; style !== null; style = result.styles[style].base) {
            if (visited.has(style) || visited.size === 16) invalid();
            visited.add(style);
        }
    }
    for (const objects of [
        result.pages,
        result.stories,
        result.frames,
        result.styles,
        result.flows,
    ])
        if (new Set(objects.map((item) => item.id)).size !== objects.length) invalid();
    for (let i = 0; i < furniture; i++, at += RECORD.publishing_furniture)
        result.furniture.push({ id: id(at) });
    // One repeated text per artwork use on a page, written in it or as a decoration.
    for (let i = 0; i < instances; i++, at += RECORD.publishing_instance) {
        const page = index(at, pages),
            item = index(at + 8, furniture);
        const lengths = Array.from({ length: 4 }, (_, field) => quantity(at + 16 + 24 * field));
        if (lengths[2].numerator === '0' || lengths[3].numerator === '0') invalid();
        result.instances.push({
            page,
            item,
            lengths,
            paint: bounded(at + 112, 65535),
            style: index(at + 120, styles, true),
        });
    }
    // A drawn shape's stroke (LANGUAGE_12 §5): whether it paints, how it is written (none, a
    // paint, a record, a line's name or by edge), its width, and its parts' words; its dash as
    // the editor's presets name it, `custom` for any other pattern.
    const graphicStroke = (at, line) => {
        const painted = bounded(at + 320, 1) === 1,
            form = ['none', 'paint', 'record', 'named', 'edges'][bounded(at + 328, 4)],
            width = quantity(at + 336),
            parts = word(at + 360),
            part = (k, words) => {
                const n = Number((parts >> BigInt(8 * k)) & 0xffn);
                if (n >= words.length) invalid();
                return words[n];
            };
        if (parts >> 48n || width.numerator === '0' || (line && !painted && form === 'none'))
            invalid();
        const heads = ['none', 'arrow', 'triangle', 'circle', 'bar'];
        const stroke = {
            painted,
            form,
            width,
            cap: part(0, ['butt', 'round', 'square']),
            join: part(1, ['miter', 'round', 'bevel']),
            align: part(2, ['center', 'inside', 'outside']),
            start: part(3, heads),
            end: part(4, heads),
            dash: part(5, ['solid', 'dashed', 'dotted', 'custom']),
        };
        if (line && stroke.align !== 'center') invalid();
        return stroke;
    };
    // Print colour (LANGUAGE_12 §5): which paints overprint, its fill's ink space (a line's
    // stroke's), and a CMYK ink's shares in hundredths of a percent.
    const graphicInk = (at) => {
        const word0 = word(at + 368),
            channels = word(at + 376),
            bits = Number(word0 & 0xffn),
            space = Number((word0 >> 8n) & 0xffn),
            wrap = Number((word0 >> 16n) & 0xffn),
            side = Number((word0 >> 24n) & 0xffn),
            gap = word0 >> 32n;
        if (bits > 3 || space > 5 || wrap > 4 || side > 5 || (gap >> 31n && gap !== 1n << 31n))
            invalid();
        const cmyk = [48n, 32n, 16n, 0n].map((shift) => Number((channels >> shift) & 0xffffn));
        if (cmyk.some((v) => v > (space === 3 ? 25500 : 10000))) invalid();
        return {
            overprint: ['none', 'fill', 'stroke', 'both'][bits],
            ink: ['rgb', 'gray', 'cmyk', 'lab', 'spot', 'registration'][space],
            cmyk: space === 2 ? cmyk : null,
            // Its text wrap (LANGUAGE_12 §5), protocol 84.
            wrap: ['none', 'bounds', 'jump', 'jump-column', 'outline'][wrap],
            // Its side (protocol 92); both: text on both sides (STATUS "Text wrap").
            wrapSide: ['largest', 'left', 'right', 'towards-spine', 'away-from-spine', 'both'][
                side
            ],
            // Its gap (protocol 92): one length in points, to the nearest hundredth, '' for none,
            // or 'edges' when written by edge.
            wrapGap: gap >> 31n ? 'edges' : gap ? String(Number(gap) / 100) : '',
        };
    };
    const graphicIds = new Set(result.frames.map((f) => f.id));
    for (let i = 0; i < graphics; ++i, at += RECORD.publishing_graphic) {
        // A drawn shape has no id; its kind is 0 rectangle, 1 line, 2 ellipse, 3 path. A path's
        // extent is its outline's, as a drawn outline's is: a declared one, drawn by its name, or
        // a union, intersection or subtraction written in place.
        const name = optionalPlaced(at),
            page = index(at + 64, pages),
            kind = bounded(at + 72, 3),
            line = kind === 1,
            path = kind === 3;
        if (name) invalid();
        const shaped = bounded(at + 240, 1) === 1,
            outlined = bounded(at + 248, 4),
            outlineName = optionalId(at + 256, true);
        if (path ? !shaped || outlined : shaped ? kind || !outlined : outlined) invalid();
        if ((outlined === 1) !== Boolean(outlineName)) invalid();
        const lengths = Array.from({ length: 5 }, (_, j) =>
            quantity(at + 80 + 24 * j, j < 2 || (line && j < 4)),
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
            rgb: Array.from({ length: 3 }, (_, j) => bounded(at + 200 + 8 * j, 255)),
            paint: bounded(at + 224, 65535),
            node: index(at + 232, nodes),
            stroke: graphicStroke(at, line),
            ...graphicInk(at),
        });
    }
    for (let i = 0; i < images; ++i, at += RECORD.publishing_image) {
        const name = optionalPlaced(at),
            page = index(at + 64, pages);
        if (name && graphicIds.has(name)) invalid();
        if (name) graphicIds.add(name);
        // At most one of width and height is written; neither is the natural size. An unwritten
        // one is null, and its bytes are zero.
        const specified = bounded(at + 208, 2);
        const lengths = Array.from({ length: 4 }, (_, j) => {
            if (j < 2 || specified & (j === 2 ? 1 : 2)) {
                const q = quantity(at + 104 + 24 * j, j < 2);
                if (j >= 2 && q.numerator === '0') invalid();
                return q;
            }
            if (bytes.subarray(at + 104 + 24 * j, at + 128 + 24 * j).some((n) => n !== 0))
                invalid();
            return null;
        });
        // Where the image tools act: the group holding it alone (parent), that group when a crop
        // or fit may edit it in place (group), and in crop space the window and the image's
        // rectangle, exactly.
        const group = index(at + 200, nodes, true),
            parent = index(at + 216, nodes, true);
        if (group !== null && group !== parent) invalid();
        result.images.push({
            id: name,
            page,
            digest: bytes.subarray(at + 72, at + 104).toString('hex'),
            lengths,
            group,
            parent,
            window: Array.from({ length: 4 }, (_, j) => quantity(at + 240 + 24 * j, true)),
            placed: Array.from({ length: 4 }, (_, j) => quantity(at + 336 + 24 * j, true)),
            paint: bounded(at + 224, 65535),
            node: index(at + 232, nodes),
        });
    }
    // The ordered page tree, and each resolved page's flattened paint order.
    const PAGE_KEYS = ['all', 'first', 'rest', 'side'];
    const FITS = [null, 'contain', 'cover', 'stretch'];
    // A group's blend modes after normal, in the engine's order (litryn_publishing_blend).
    const BLENDS = [
        'multiply',
        'screen',
        'overlay',
        'darken',
        'lighten',
        'color-dodge',
        'color-burn',
        'hard-light',
        'soft-light',
        'difference',
        'exclusion',
        'hue',
        'saturation',
        'color',
        'luminosity',
    ];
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
    const OWNER_KINDS = ['page', 'flow', 'artwork'],
        NODE_KINDS = ['group', 'frame', 'graphic', 'image', 'instance', 'text'],
        LAYER_KINDS = ['group', 'frame', 'graphic', 'image', 'region', 'item', 'instance'];
    for (let i = 0; i < owners; ++i, at += RECORD.publishing_owner) {
        const word64 = (k) => at + 64 + k * 8;
        const kind = OWNER_KINDS[bounded(word64(0), 2)];
        const first = bounded(word64(2), nodes),
            end = bounded(word64(3), nodes);
        if (first > end) invalid();
        result.owners.push({
            kind,
            id: id(at, false, false, false, true), // A spread's own children: @spreadN.
            flow: index(word64(1), flows, true),
            first,
            end,
            reveal: {
                start: bounded(word64(4), sourceLength),
                length: bounded(word64(5), sourceLength),
            },
        });
    }
    const BUILT_IN = ['black', 'white', 'paper', 'registration'];
    const nodePaint = (at) => {
        const n = bounded(at, 5 + values);
        return n === 0
            ? { kind: 'none' }
            : n === 1
              ? { kind: 'written' }
              : n < 6
                ? { kind: 'named', name: BUILT_IN[n - 2] }
                : { kind: 'named', value: n - 6 };
    };
    // A box's stroke by edge (LANGUAGE_12 §12), top, right, bottom and left: how each edge is
    // written, its paint, and its width when it paints; null when its stroke is not by edge.
    const nodeEdges = (at) => {
        const edges = ['top', 'right', 'bottom', 'left'].map((edge, k) => {
            const base = at + 888 + 40 * k,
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
        const stroked = word(at + 816) !== 0n,
            strokeForm = ['none', 'paint', 'record', 'named', 'edges'][bounded(at + 824, 4)],
            corner = ['none', 'length', 'record'][bounded(at + 856, 2)],
            edges = nodeEdges(at);
        // Only a frame carries its paint; a stroke's width is there when it is painted; a
        // frame's edges are there exactly when its stroke is by edge.
        if (
            (kind !== 'frame' && (word(at + 808) || stroked || word(at + 824))) ||
            (stroked && word(at + 840) === 0n) ||
            (kind === 'frame' && (strokeForm === 'edges') !== (edges !== null))
        )
            invalid();
        // Its four corners (protocol 126), top-left at 864 and the others from 1088, when a
        // corner is written; at 1160 what it takes from its object style.
        const styled = word(at + 1160);
        if (
            styled > 7n ||
            (corner === 'none' && bytes.subarray(at + 1088, at + 1160).some((n) => n !== 0))
        )
            invalid();
        const radii =
            corner === 'none'
                ? null
                : [
                      quantity(at + 864),
                      quantity(at + 1088),
                      quantity(at + 1112),
                      quantity(at + 1136),
                  ];
        return {
            fill: nodePaint(at + 808),
            stroke: nodePaint(at + 816),
            strokeForm,
            strokeWidth: word(at + 840) === 0n ? null : quantity(at + 832),
            corner,
            radius: radii ? radii[0] : null,
            radii,
            styled: {
                fill: (styled & 1n) !== 0n,
                stroke: (styled & 2n) !== 0n,
                corner: (styled & 4n) !== 0n,
            },
            edges,
        };
    };
    for (let i = 0; i < nodes; ++i, at += RECORD.publishing_node) {
        const word64 = (k) => at + 64 + k * 8;
        const end = bounded(word64(3), nodes),
            depth = bounded(word64(4), 16);
        if (end <= i) invalid();
        const kind = NODE_KINDS[bounded(word64(0), 5)];
        // Bits 0 to 7 say which effects it has, bits 8 to 12 its blend mode (zero for normal),
        // bits 13 and 14 a shadow and a glow, bit 15 a feather (its length at 1032).
        const flags = bounded(at + 128, 0xffff),
            blend = (flags >> 8) & 31;
        if (blend > BLENDS.length) invalid();
        // A group's shadow or glow, 112 bytes each from 808: paint 0xRRGGBB, offset x and y,
        // blur and opacity, merged over the defaults; zero where it has none.
        // A group's feather: a positive length at 1032, exactly when bit 15 says so.
        const feather = () => {
            const n = word(at + 1032),
                d = word(at + 1040);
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
            const base = at + 808 + 112 * which;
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
        // A group's, a use's or (protocol 125) an image's text wrap (W2c, W2d, protocol 96): its
        // kind, side and gap at 1048 as a graphic's word at 368 holds them; zero for any other
        // node.
        const wraps = kind === 'group' || kind === 'instance' || kind === 'image';
        const groupWrap = () => {
            const w = word(at + 1048),
                wrap = Number((w >> 16n) & 0xffn),
                side = Number((w >> 24n) & 0xffn),
                gap = w >> 32n;
            if (
                (w & 0xffffn) !== 0n ||
                wrap > 4 ||
                side > 5 ||
                (gap >> 31n && gap !== 1n << 31n) ||
                (!wraps && w !== 0n)
            )
                invalid();
            return {
                wrap: ['none', 'bounds', 'jump', 'jump-column', 'outline'][wrap],
                wrapSide: ['largest', 'left', 'right', 'towards-spine', 'away-from-spine', 'both'][
                    side
                ],
                wrapGap: gap >> 31n ? 'edges' : gap ? String(Number(gap) / 100) : '',
            };
        };
        if (!wraps && word(at + 1048) !== 0n) invalid();
        // Only a box carries corners and what it takes from its style (protocol 126).
        if (
            kind !== 'frame' &&
            kind !== 'graphic' &&
            bytes.subarray(at + 1088, at + 1168).some((n) => n !== 0)
        )
            invalid();
        // How a group arranges its children (LANGUAGE_12 §5, protocol 117): at 1056 its kind in
        // bits 0 and 1, bit 2 a grid counted by rows, bit 3 a node an arrangement moves, a
        // grid's count from bit 16; its gap at 1064 when it arranges.
        const arranging = word(at + 1056),
            arrange = Number(arranging & 3n),
            count = Number(arranging >> 16n);
        if (
            (arranging & 0xfff0n) !== 0n ||
            count > 65535 ||
            (arrange !== 0 && kind !== 'group') ||
            (arrange === 3) !== (count !== 0) ||
            ((arranging & 4n) !== 0n && arrange !== 3) ||
            (arrange === 0 && bytes.subarray(at + 1064, at + 1088).some((n) => n !== 0))
        )
            invalid();
        const ratio = (slot, signed = false) => {
            const base = at + 288 + slot * 24;
            return word(base + 8) === 0n ? null : quantity(base, signed);
        };
        result.nodes.push({
            id: optionalId(at),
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
            nonPrinting: bounded(at + 136, 1) === 1,
            ...(kind === 'instance'
                ? { artwork: Number(word(at + 608)), use: (flags & 128) !== 0 }
                : {}),
            // The pages a decoration is on: every one, or by its key.
            on: PAGE_KEYS[bounded(at + 616, 3)],
            // Its document layer, on a top-level row when the document declares layers.
            layer:
                bytes[at + 624] === 0
                    ? bytes.subarray(at + 624, at + 688).some((n) => n !== 0)
                        ? invalid()
                        : null
                    : id(at + 624),
            // Local to page coordinates, Q31.32: a, b, c, d, e, f. For display and for mapping a
            // gesture to an exact local delta; nothing here grants an edit.
            world: Array.from({ length: 6 }, (_, j) =>
                String(BigInt.asIntN(64, word(at + 144 + j * 8))),
            ),
            // Its children's coordinates to the page: world, then a group's fit.
            content: Array.from({ length: 6 }, (_, j) =>
                String(BigInt.asIntN(64, word(at + 688 + j * 8))),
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
                                  ? [quantity(at + 192, true), quantity(at + 216, true)]
                                  : null,
                          origin:
                              word(at + 248) !== 0n
                                  ? [quantity(at + 240, true), quantity(at + 264, true)]
                                  : null,
                          rotation: flags & 2 ? ratio(0, true) : null,
                          scale: flags & 4 ? [ratio(1, true), ratio(2, true)] : null,
                          opacity: flags & 32 ? ratio(3) : null,
                          clipId: optionalId(at + 384, true),
                          maskId: optionalId(at + 448),
                          clipRect:
                              flags & 8 && word(at + 520) !== 0n
                                  ? Array.from({ length: 4 }, (_, j) =>
                                        quantity(at + 512 + 24 * j, j < 2),
                                    )
                                  : null,
                          // A group's box, how its children fit it, and `clip: bounds`.
                          box:
                              word(at + 744) !== 0n
                                  ? [quantity(at + 736), quantity(at + 760)]
                                  : null,
                          fit: FITS[bounded(at + 784, 3)],
                          contentAlign: POSITIONS[bounded(at + 792, 8)],
                          clipBounds: bounded(at + 800, 2) === 1,
                          // `clip: outline` (protocol 117): its children's combined outline.
                          clipOutline: bounded(at + 800, 2) === 2,
                          blend: blend ? BLENDS[blend - 1] : null,
                          // Its shadow and glow, each part as merged (LANGUAGE_12 §5).
                          shadow: kind === 'group' ? shade(0) : null,
                          glow: kind === 'group' ? shade(1) : null,
                          feather: kind === 'group' ? feather() : null,
                          // Its text wrap (W2c, protocol 96): as a graphic's.
                          ...groupWrap(),
                          // Its arrangement (protocol 117): none, row, column or grid; a grid's
                          // columns or rows; the gap. `arranged`: an arrangement moves it.
                          arrange: ['none', 'row', 'column', 'grid'][arrange],
                          columns: arrange === 3 && !(arranging & 4n) ? count : null,
                          rows: arrange === 3 && arranging & 4n ? count : null,
                          gap: arrange ? quantity(at + 1064) : null,
                          arranged: (arranging & 8n) !== 0n,
                      },
                  }
                : {}),
            // A frame's own paint and a frame's or rectangle's corner (LANGUAGE_12 §5): each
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
    // An image's parent is the group above its node, holding it alone.
    for (const image of result.images)
        if (
            image.parent !== null &&
            (result.nodes[image.node].parent !== image.parent ||
                result.nodes[image.parent].kind !== 'group' ||
                result.nodes[image.parent].end !== image.node + 1)
        )
            invalid();
    for (let i = 0; i < layers; ++i, at += RECORD.publishing_layer) {
        // Bits 8 up: one more than the document layer of an artwork's part, zero for all of it.
        const kindWord = word(at + 32);
        if ((kindWord & 0xffn) > 6n || kindWord >> 8n > 16n) invalid();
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
            paint: bounded(at + 48, 65535),
            source: word(at + 56) === NONE ? null : bounded(at + 56, bytes.length),
            part: part ? part - 1 : null,
        });
    }
    for (let i = 0; i < shapes; ++i, at += RECORD.publishing_shape)
        // A declared outline, or a library's by its qualified name (`house.lens`).
        result.shapes.push({ id: id(at, false, true) });
    // Text an explanation shows: never parsed back, and never authority for an edit.
    const shown = (from, size) => {
        const raw = bytes.subarray(from, from + size),
            end = raw.indexOf(0);
        return raw.subarray(0, end < 0 ? size : end).toString('latin1');
    };
    for (let i = 0; i < fonts; ++i, at += RECORD.publishing_font) {
        const raw = bytes.subarray(at, at + 128),
            end = raw.indexOf(0);
        result.fonts.push({
            family: raw.subarray(0, end < 0 ? 128 : end).toString('utf8'),
            face: ['regular', 'bold', 'italic', 'bold-italic'][bounded(at + 128, 3)],
        });
    }
    for (let i = 0; i < values; ++i, at += RECORD.publishing_value)
        result.values.push({
            id: id(at, false, true),
            start: bounded(at + 64, sourceLength),
            length: bounded(at + 72, sourceLength),
            readers: bounded(at + 80, bytes.length),
            spelled: shown(at + 88, 64),
            expression: shown(at + 152, 128),
        });
    for (let i = 0; i < bindings; ++i, at += RECORD.publishing_binding) {
        // A field computed by a value function's call reads no shared value: -1.
        const value = word(at + 112) === 0xffffffffffffffffn ? -1 : bounded(at + 112, values);
        if (value === values) invalid();
        result.bindings.push({
            owner: shown(at, 64),
            field: shown(at + 64, 32),
            start: bounded(at + 96, sourceLength),
            length: bounded(at + 104, sourceLength),
            value,
            spelled: shown(at + 120, 64),
        });
    }
    // A ready graph ends with the document's identity and its CMYK profile's path: five lengths,
    // then each value's bytes padded to eight; then its layers, bottom first: their count, the
    // non-printing ones' bits, and each name; then its baseline grid (protocol 80).
    result.documentLayers = [];
    if (outcome === 0) {
        const lengths = [0, 1, 2, 3, 4].map((k) => bounded(at + k * 8, bytes.length));
        at += 40;
        const [title, author, description, keywords, cmykProfile] = lengths.map((length) => {
            if (at + length > bytes.length) invalid();
            const value = bytes.subarray(at, at + length).toString('utf8');
            at += length + ((8 - (length % 8)) % 8);
            return value;
        });
        result.identity = { title, author, description, keywords, cmykProfile };
        if (at + 16 > bytes.length) invalid();
        const count = bounded(at, 16),
            nonPrinting = bounded(at + 8, 2 ** count - 1);
        at += 16;
        if (at + count * 64 > bytes.length) invalid();
        for (let k = 0; k < count; ++k, at += 64)
            result.documentLayers.push({
                name: id(at),
                nonPrinting: (nonPrinting & (1 << k)) !== 0,
            });
        for (const layer of result.layers)
            if (layer.part !== null && layer.part >= count) invalid();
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
        // The paper's colour (protocol 116): set, 0xRRGGBB, and its name when it is one.
        if (at + 80 > bytes.length) invalid();
        const named = bytes.subarray(at + 16, at + 80),
            end = named.indexOf(0) < 0 ? 64 : named.indexOf(0);
        if (named.subarray(end).some((n) => n !== 0)) invalid();
        const name = named.subarray(0, end).toString('utf8');
        if (bounded(at, 1) === 1) result.paper = { rgb: bounded(at + 8, 0xffffff), name };
        else if (bounded(at + 8, 0) !== 0 || name) invalid();
        at += 80;
        // An editing control's text (protocol 123): UTF-8 up to its first zero, zero after it.
        const editable = (from, size) => {
            const raw = bytes.subarray(from, from + size),
                end = raw.indexOf(0);
            if (end < 0 || raw.subarray(end).some((n) => n !== 0)) invalid();
            return raw.subarray(0, end).toString('utf8');
        };
        // Then (protocol 123) artworks' inputs (LANGUAGE_12 §3): their count and the count of
        // values uses give them; each input's artwork, name, kind (a length, colour or paint)
        // and default as written (the type a required one names), empty when it does not fit.
        if (at + 16 > bytes.length) invalid();
        const inputs = bounded(at, bytes.length),
            useArguments = bounded(at + 8, bytes.length);
        at += 16;
        if (
            at + inputs * RECORD.publishing_input + useArguments * RECORD.publishing_argument >
            bytes.length
        )
            invalid();
        for (let i = 0; i < inputs; ++i, at += RECORD.publishing_input) {
            const owner = index(at, result.owners.length),
                flags = word(at + 72);
            if (
                result.owners[owner].kind !== 'artwork' ||
                (flags & ~0x1ffn) !== 0n ||
                (flags & 0xffn) > 2n
            )
                invalid();
            result.inputs.push({
                owner,
                id: id(at + 8),
                kind: ['length', 'color', 'paint'][Number(flags & 0xffn)],
                required: (flags & 0x100n) !== 0n,
                text: editable(at + 80, 128),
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
    return result;
}
