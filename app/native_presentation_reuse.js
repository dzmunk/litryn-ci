'use strict';
// Exact producer markup partitions. This is paint identity, never source or
// geometry authority. Unknown structure refuses reuse; the cold renderer remains.
window.litrynPaintResources = (definitions) => {
    const paths = new Map();
    // Producer names are g<face * 2^32 + glyph>, and after `v` a variable face's
    // instance code, independent of first use, so an earlier new glyph cannot
    // renumber later pages. Names are unique; the bindings below prove each one
    // denotes exactly one face/glyph resource.
    for (const match of definitions.matchAll(
        /<path id="(g(?:0|[1-9][0-9]{0,19})(?:v[1-9][0-9]{0,7})?)" d="[^"]*"\/>/g,
    )) {
        if (paths.has(match[1])) throw Error('Duplicate native outline');
        paths.set(match[1], match[0]);
    }
    return paths;
};
window.litrynPaintParts = (markup) => {
    if (typeof markup !== 'string') throw Error('Invalid native paint size');
    const at = markup.indexOf('<section data-page=');
    if (at < 0) return { definitions: markup, pages: [] };
    const definitions = markup.slice(0, at),
        pages = [];
    let cursor = at;
    while (cursor < markup.length) {
        // Cursor advances through the already bounded complete artifact; no
        // new page-count admission limit is imposed by presentation reuse.
        const end = markup.indexOf('</section>', cursor);
        if (end < 0) throw Error('Incomplete native page');
        const section = markup.slice(cursor, end + 10);
        const start = section.indexOf('<s' + 'vg class="page" '),
            open = section.indexOf('>', start),
            close = section.lastIndexOf('</s' + 'vg>');
        if (
            !section.startsWith('<section data-page="' + pages.length + '" ') ||
            start < 0 ||
            open < 0 ||
            close < 0
        )
            throw Error('Invalid native page structure');
        pages.push({
            before: section.slice(0, open + 1),
            paint: section.slice(open + 1, close),
            after: section.slice(close),
        });
        cursor = end + 10;
    }
    return { definitions, pages };
};
// The same partition read from the body's units (PUBLISHING "Update transport"): a page's
// paint, its svg element, is its units (kind 1 its lead and the rest after each line, kind 5 each
// line), keyed by their digests, between the units holding the section tags. Each page's parts are
// views of its own units' text, so an unchanged page is found by its units' keys and nothing joins
// or scans the whole body. Returns the body before the article's content
// (`head`), after it (`tail`), the definitions (and their key when one unit holds them) and the
// pages with their keys; null when the units do not have this layout, and the body is read whole.
// Whether two pages' units (litrynPaintUnits `keys`) are the same units in order.
window.litrynSameUnits = (a, b) =>
    !!a && (a === b || (!!b && a.length === b.length && a.every((key, i) => key === b[i])));
const litrynPageUnit = (unit) => unit.text.startsWith('<s' + 'vg class="page" ');
// A page of its own units, `section` the text before them and `after` what closes it; null when
// they aren't one. Its svg's opening tag is in its lead and its closing tag ends its last unit, so
// only a page whose paint is read joins its units. It holds nothing but its own units' text: the
// next publication has the same page again while these units stand.
const litrynUnitsPage = (own, section, after) => {
    const keys = own.every((u) => u.key) ? own.map((u) => u.key) : null,
        lead = own[0].text,
        final = own[own.length - 1].text,
        open = lead.indexOf('>'),
        close = final.lastIndexOf('</s' + 'vg>');
    if (open < 0 || close < 0 || close + 6 !== final.length) return null;
    if (own.length === 1 && close < open) return null;
    let paint = own.length === 1 ? lead.slice(open + 1, close) : null;
    return {
        keys,
        // One key for the page's units together, made only when asked.
        get key() {
            return keys && keys.join('');
        },
        before: section + lead.slice(0, open + 1),
        get paint() {
            if (paint === null)
                paint =
                    lead.slice(open + 1) +
                    own
                        .slice(1, -1)
                        .map((u) => u.text)
                        .join('') +
                    final.slice(0, close);
            return paint;
        },
        after: final.slice(close) + after,
    };
};
{
    // The units read last from the first page's on, and of each page where its own begin, the text
    // before them, the page, and the text after its end.
    let last = { units: [], pages: [] };
    window.litrynPaintUnits = (units) => {
        if (!Array.isArray(units)) return null;
        const first = units.findIndex(litrynPageUnit);
        if (first < 0) return null;
        const prefix = units.slice(0, first),
            opening = prefix.map((u) => u.text).join(''),
            article = opening.indexOf('<article id="document"'),
            content = opening.indexOf('>', article) + 1,
            sectionAt = opening.indexOf('<section data-page=', content);
        if (article < 0 || !content || sectionAt < 0) return null;
        // The definitions are one unit when the units before them end where the article opens.
        let definitionsKey = null;
        for (let i = 0, at = 0; i < prefix.length; at += prefix[i].text.length, i++)
            if (at === content && at + prefix[i].text.length === sectionAt) {
                definitionsKey = prefix[i].key || null;
                break;
            }
        const rest = units.slice(first),
            [start, end] = rest.every(Object.isFrozen)
                ? window.litrynSameEnds(last.units, rest)
                : [0, 0],
            moved = rest.length - last.units.length,
            pages = [];
        let section = opening.slice(sectionAt);
        for (let at = 0; at < rest.length; ) {
            if (!section.startsWith('<section data-page="' + pages.length + '" ')) return null;
            // The last publication's page here, if it stands between the same texts.
            const was = last.pages[pages.length],
                stands =
                    was?.section === section &&
                    ((was.at === at && at + was.length <= start) ||
                        (was.at + moved === at && at >= rest.length - end)),
                after = stands && rest[at + was.length];
            let length, page, next;
            if (stands && (!after || litrynPageUnit(after))) ({ length, page, next } = was);
            else {
                // The page's units: its lead, then its lines and the rest after each.
                let own = at + 1;
                while (
                    own < rest.length &&
                    (rest[own].kind === 5 || (rest[own].kind === 1 && !litrynPageUnit(rest[own])))
                )
                    own++;
                let between = '';
                length = own - at;
                for (; at + length < rest.length && !litrynPageUnit(rest[at + length]); length++)
                    between += rest[at + length].text;
                const close = between.indexOf('</section>') + 10;
                if (close < 10) return null;
                page = litrynUnitsPage(rest.slice(at, own), section, between.slice(0, close));
                if (!page) return null;
                next = between.slice(close);
            }
            pages.push({ at, length, section, page, next });
            section = next;
            at += length;
        }
        if (!section.startsWith('</article>')) return null;
        last = { units: rest, pages };
        return {
            head: opening.slice(0, content),
            tail: section,
            definitions: opening.slice(content, sectionAt),
            definitionsKey,
            pages: pages.map(({ page }) => page),
        };
    };
}
// Fixed native clipped PNG elements; exact bytes and all geometry stay in the
// visual key. Neither metadata nor pixels grant text interaction authority.
const LITRYN_SCALAR = '-?(?:0|[1-9][0-9]{0,6})\\.[0-9]{9}';
const LITRYN_SIZE = '(?:0|[1-9][0-9]{0,6})\\.[0-9]{9}';
// A placed PDF page's preview (text_svg.c pdf_placeholder): no renderer draws the page, so its box
// is an SVG image of exactly this markup, with the file's name and page and the notice.
const litrynPlacedPage = (() => {
    const z = LITRYN_SIZE,
        n = LITRYN_SCALAR,
        text = `font-family="sans-serif" font-size="${z}" text-anchor="middle" fill="#3d3a33"`;
    return new RegExp(
        `^<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${z} ${z}" preserveAspectRatio="none">` +
            `<rect width="${z}" height="${z}" fill="#f2efe8" stroke="#8c8577" stroke-width="${z}"/>` +
            `<path d="M0 0L${z} ${z}M${z} 0L0 ${z}" stroke="#cfc9bc" stroke-width="${z}"/>` +
            `<text x="${z}" y="${n}" ${text}>[A-Za-z0-9._-]{1,63}, page [1-9][0-9]{0,9}</text>` +
            `<text x="${z}" y="${n}" ${text}>placed PDF pages paint in PDF output only</text></svg>$`,
    );
})();
// Canonical base64 text: whole quanta of the alphabet, `=` only as one quantum's padding. Checked
// without a pattern that backtracks per quantum, which overflows the regular expression stack on
// an image of a few megabytes.
const litrynCanonicalBase64 = (data) => {
    const body = data.endsWith('==')
        ? data.slice(0, -2)
        : data.endsWith('=')
          ? data.slice(0, -1)
          : data;
    return data.length % 4 === 0 && !/[^A-Za-z0-9+/]/.test(body);
};
// Base64 to its bytes as characters, without atob (absent in a bare script context).
const litrynBase64Text = (data) => {
    const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
    let out = '',
        held = 0,
        bits = 0;
    for (const c of data) {
        if (c === '=') break;
        held = (held << 6) | alphabet.indexOf(c);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += String.fromCharCode((held >> bits) & 255);
        }
    }
    return out;
};
// A publication holds at most this many paint records, so a source id stays below it.
const LITRYN_PAINT_RECORDS = 16384;
const litrynImageMarkup = (paint, ids, scope) => {
    const scalar = LITRYN_SCALAR,
        size = LITRYN_SIZE;
    const pattern = new RegExp(
        '<svg data-image="([^"<>]*)" x="(' +
            scalar +
            ')" y="(' +
            scalar +
            ')" width="(' +
            size +
            ')" height="(' +
            size +
            ')" viewBox="([^"<>]*)" overflow="hidden" pointer-events="none"><(image|use) x="(' +
            scalar +
            ')" y="(' +
            scalar +
            ')" width="(' +
            size +
            ')" height="(' +
            size +
            // An EXIF orientation (PUBLISHING "Immutable image paint"): the stored picture
            // under a quarter-turn or mirror matrix, the browser's own turning off.
            ')"(?: transform="matrix\\(((?:-?1|0)\\.0{9}(?: (?:-?1|0)\\.0{9}){3}) (' +
            scalar +
            ') (' +
            scalar +
            ')\\)")?( style="image-orientation:none")?(?: filter="url\\(#(litryn-adjust-[0-9]+_[0-9]+)\\)")?(?: preserveAspectRatio="none" href="data:image/(png|jpeg|svg\\+xml);base64,([A-Za-z0-9+/=]+)"| href="#litryn-image-([0-9a-f]{64})")/></svg>',
        'g',
    );
    const stripped = paint.replace(
        pattern,
        (
            element,
            tuple,
            x,
            y,
            width,
            height,
            viewBox,
            tag,
            left,
            top,
            iw,
            ih,
            turn,
            tx,
            ty,
            unturned,
            filter,
            mime,
            data,
            picture,
        ) => {
            if (
                !/^1 (?:0|[1-9][0-9]{0,4}) [0-9a-f]{64}(?: (?:0|-?[1-9][0-9]{0,18})){12}$/.test(
                    tuple,
                )
            )
                throw Error('Invalid native image tuple');
            const fields = tuple.split(' '),
                id = Number(fields[1]),
                v = fields.slice(3).map(BigInt);
            // Artwork paints once per use, so only a page with no scopes has unique ids.
            if (
                id >= LITRYN_PAINT_RECORDS ||
                (!scope && ids.has(id)) ||
                v.some((n) => n < -9223372036854775808n || n > 9223372036854775807n)
            )
                throw Error('Invalid native image identity');
            ids.add(id);
            // frame, then what shows, then the whole placed image. What shows is inside the image;
            // a clip window may leave the frame, and a covering image exceeds it.
            for (let axis = 0; axis < 2; axis++) {
                if (
                    v[axis] >= v[axis + 2] ||
                    v[axis + 4] >= v[axis + 6] ||
                    v[axis + 8] >= v[axis + 10] ||
                    v[axis + 4] < v[axis + 8] ||
                    v[axis + 6] > v[axis + 10] ||
                    v[axis + 10] - v[axis + 8] > 9223372036854775807n
                )
                    throw Error('Invalid native image bounds');
            }
            if (
                viewBox !== [x, y, width, height].join(' ') ||
                [x, y, left, top].some((n) => Math.abs(Number(n)) > 1000000) ||
                [width, height, iw, ih].some((n) => Number(n) <= 0 || Number(n) > 1000000) ||
                (filter !== undefined && !scope?.filters.has(filter))
            )
                throw Error('Invalid native image geometry');
            // Sections paint places a file's picture by its digest: a symbol defined once, before
            // the pages, whose image has the browser's turning off.
            const used = tag === 'use';
            if (used !== (picture !== undefined) || (used && (unturned || picture !== fields[2])))
                throw Error('Invalid native image reference');
            // A raster image always has the browser's turning off; a turn is one of EXIF's seven
            // (each row and column one unit), drawn from the origin, its place on the page.
            if (
                (!used && (mime === 'svg+xml') === (unturned !== undefined)) ||
                (turn !== undefined &&
                    (mime === 'svg+xml' ||
                        Number(left) !== 0 ||
                        Number(top) !== 0 ||
                        [tx, ty].some((n) => Math.abs(Number(n)) > 1000000) ||
                        (() => {
                            const [a, b, c, d] = turn.split(' ').map(Number);
                            return (
                                Math.abs(a) + Math.abs(c) !== 1 ||
                                Math.abs(b) + Math.abs(d) !== 1 ||
                                Math.abs(a) + Math.abs(b) !== 1 ||
                                (a === 1 && d === 1)
                            );
                        })()))
            )
                throw Error('Invalid native image orientation');
            if (
                !used &&
                // A PNG's signature, a JPEG's SOI and first marker (FF D8 FF), or a placed PDF
                // page's box, whole, or a placed SVG's empty place (its drawing follows).
                ((mime === 'svg+xml'
                    ? !litrynPlacedPage.test(litrynBase64Text(data)) &&
                      litrynBase64Text(data) !== '<svg xmlns="http://www.w3.org/2000/svg"/>'
                    : !data.startsWith(mime === 'png' ? 'iVBORw0KGgo' : '/9j/')) ||
                    !litrynCanonicalBase64(data))
            )
                throw Error('Invalid native image encoding');
            return '';
        },
    );
    if (stripped.includes('data-image')) throw Error('Unknown native image structure');
    return stripped;
};
// One closed path: absolute M, L, Q, C and Z with fixed signed decimals.
const litrynPathData = (path) => {
    const number = new RegExp('^' + LITRYN_SCALAR + '$'),
        pairs = { M: 1, L: 1, Q: 2, C: 3 },
        words = path.split(' ');
    if (words[0] !== 'M') return false;
    for (let at = 0; at < words.length; ) {
        const verb = words[at++];
        if (verb === 'Z') continue;
        const count = pairs[verb];
        if (!count || at + count * 2 > words.length) return false;
        for (let i = 0; i < count * 2; i++) {
            const word = words[at++];
            if (!number.test(word) || Math.abs(Number(word)) > 1000000) return false;
        }
    }
    return true;
};
// Gradients (LANGUAGE §5), a fill's, a stroke's or a text line's: a closed definition each, two
// or more stops in page inches (a radial one a circle, or an ellipse as the unit circle under a
// gradientTransform), named by what follows it. Checked and removed: the paint without
// them, and their ids.
const litrynGradientMarkup = (paint) => {
    const scalar = LITRYN_SCALAR;
    const gradients = new Set();
    const gradient = new RegExp(
        '<defs><(linear|radial)Gradient id="(litryn-gradient-[0-9]+_[0-9]+)" gradientUnits="userSpaceOnUse"(?: x1="(' +
            scalar +
            ')" y1="(' +
            scalar +
            ')" x2="(' +
            scalar +
            ')" y2="(' +
            scalar +
            ')"| cx="(' +
            scalar +
            ')" cy="(' +
            scalar +
            ')" r="(' +
            scalar +
            ')"(?: gradientTransform="matrix\\((' +
            scalar +
            ') (' +
            scalar +
            ') (' +
            scalar +
            ') (' +
            scalar +
            ') (' +
            scalar +
            ') (' +
            scalar +
            ')\\)")?)>((?:<stop offset="' +
            scalar +
            '" stop-color="#[0-9a-f]{6}"/>){2,})</(linear|radial)Gradient></defs>',
        'g',
    );
    const defined = paint.replace(gradient, (element, kind, id, ...rest) => {
        // x1 y1 x2 y2, or cx cy r and an ellipse's map (a placed SVG's radial gradient whose map
        // keeps no circle: the unit circle under it).
        const values = rest.slice(0, 13).filter((v) => v !== undefined);
        if (
            kind !== rest[14] ||
            gradients.has(id) ||
            (kind === 'linear'
                ? values.length !== 4
                : values.length !== 3 && values.length !== 9) ||
            values.some((v) => Math.abs(Number(v)) > 1000000)
        )
            throw Error('Invalid native gradient');
        gradients.add(id);
        return '';
    });
    if (defined.includes('Gradient')) throw Error('Unknown native gradient');
    return { defined, gradients };
};
// Closed native shape markup. It supplies exact paint/key data only. Source
// selection still belongs to the current graph and native interaction owners.
const litrynGraphicMarkup = (paint, ids, scope) => {
    const scalar = LITRYN_SCALAR;
    const point = scalar + ' ' + scalar;
    const rectangle = new RegExp(
        '^M ' + point + ' L ' + point + ' L ' + point + ' L ' + point + ' Z$',
    );
    const line = new RegExp('^M ' + point + ' L ' + point + '$');
    const { defined, gradients } = litrynGradientMarkup(paint);
    const filled = (fill, color) =>
        fill === color ||
        (/^url\(#litryn-gradient-[0-9]+_[0-9]+\)$/.test(fill) && gradients.has(fill.slice(5, -1)));

    // A shape's records share its source (LANGUAGE §5): its fill, then its stroke, kind 1 or 3;
    // or a clipped stroke (aligned outside), then its fill; or an unclipped stroke, then its
    // arrowheads, filled. A box stroked by edge (§12) has an open unclipped kind 3 record for each
    // run of its edges, one after another.
    let previous = -1,
        stage = '';
    const stripped = defined.replace(
        /<path data-graphic="([^"]*)" d="([^"]*)" fill="([^"]*)"( fill-rule="evenodd")?(?: stroke="([^"]*)" stroke-width="([^"]*)"((?: stroke-linecap="(?:round|square)")?(?: stroke-linejoin="(?:round|bevel)")?(?: stroke-miterlimit="[0-9.]*")?(?: stroke-dasharray="[^"]*")?(?: clip-path="url\(#litryn-clip-[0-9]+_[0-9]+\)")?))? pointer-events="none"\/>/g,
        (element, tuple, path, fill, evenOdd, stroke, width, style) => {
            if (!/^1 (?:0|[1-9][0-9]{0,4}) [0-4](?: (?:0|-?[1-9][0-9]{0,18})){8}$/.test(tuple))
                throw Error('Invalid native graphic tuple');
            const f = tuple.split(' ').map(BigInt),
                id = Number(f[1]),
                stroking = f[2] === 1n || f[2] === 3n;
            // A stroke's line: an even number of positive dashes, and an aligned outline's clip
            // defined on this page.
            const dashes = / stroke-dasharray="([^"]*)"/.exec(style ?? '')?.[1]?.split(' ');
            // A placed SVG's miter limit, from 1 to 1000; its fills' even-odd rule.
            const miter = / stroke-miterlimit="([^"]*)"/.exec(style ?? '')?.[1];
            if (
                (miter !== undefined &&
                    (!new RegExp('^' + LITRYN_SIZE + '$').test(miter) ||
                        Number(miter) < 1 ||
                        Number(miter) > 1000)) ||
                (evenOdd && stroke !== undefined)
            )
                throw Error('Invalid native line');
            const clip = / clip-path="url\(#([^)]*)\)"/.exec(style ?? '')?.[1];
            const head = f[2] === 4n,
                outside = clip !== undefined && !!scope?.outsides?.has(clip),
                run = f[2] === 3n && clip === undefined && !path.includes('Z');
            const again =
                id === previous &&
                (stage === 'fill'
                    ? stroking && !outside
                    : stage === 'outside'
                      ? f[2] === 0n || f[2] === 2n
                      : stage === 'run'
                        ? head || run
                        : (stage === 'stroke' || stage === 'head') && head);
            if (head && !again) throw Error('Invalid native arrowhead');
            stage = !stroking
                ? head
                    ? 'head'
                    : again
                      ? 'done'
                      : 'fill'
                : run
                  ? 'run'
                  : clip === undefined
                    ? 'stroke'
                    : outside && !again
                      ? 'outside'
                      : 'done';
            previous = id;
            if (
                (dashes &&
                    (dashes.length % 2 ||
                        dashes.some(
                            (n) =>
                                !new RegExp('^' + LITRYN_SIZE + '$').test(n) ||
                                Number(n) <= 0 ||
                                Number(n) > 1000000,
                        ))) ||
                (clip !== undefined && (f[2] !== 3n || !scope?.clips?.has(clip)))
            )
                throw Error('Invalid native line');
            if (
                id >= LITRYN_PAINT_RECORDS ||
                (!scope && !again && ids.has(id)) ||
                f.slice(3, 8).some((n) => n < -9223372036854775808n || n > 9223372036854775807n) ||
                f.slice(8).some((n) => n < 0n || n > 255n)
            )
                throw Error('Invalid native graphic values');
            ids.add(id);
            const color =
                '#' +
                f
                    .slice(8)
                    .map((n) => Number(n).toString(16).padStart(2, '0'))
                    .join('');
            // A stroke's paint is its colour or a gradient, as a fill's is (LANGUAGE §5).
            const stroked = () =>
                fill === 'none' &&
                filled(stroke, color) &&
                new RegExp('^' + LITRYN_SIZE + '$').test(width) &&
                Number(width) > 0 &&
                Number(width) <= 1000000 &&
                f[7] > 0n;
            if (f[2] === 3n) {
                // An outline stroked: a rectangle's edges, an ellipse, or a path's outlines, open
                // or closed. Its extent is its outline's, as a filled shape's is: a path's may lie
                // left of or above its origin.
                if (!litrynPathData(path) || !stroked())
                    throw Error('Invalid native stroked shape');
            } else if (f[2] === 2n || f[2] === 4n) {
                // A filled shape, or an arrowhead filled after its stroke: its extent is the
                // derived rings', and stroke stays zero.
                if (
                    !litrynPathData(path) ||
                    !filled(fill, color) ||
                    stroke !== undefined ||
                    f[7] !== 0n
                )
                    throw Error('Invalid native filled shape');
            } else if (f[2] === 0n) {
                if (
                    !rectangle.test(path) ||
                    !filled(fill, color) ||
                    stroke !== undefined ||
                    f[5] <= f[3] ||
                    f[6] <= f[4] ||
                    f[7] !== 0n
                )
                    throw Error('Invalid native rectangle');
            } else if (!line.test(path) || !stroked() || (f[3] === f[5] && f[4] === f[6]))
                throw Error('Invalid native line');
            if (
                path
                    .split(' ')
                    .filter((n) => !'MLQCZ'.includes(n))
                    .some((n) => Math.abs(Number(n)) > 1000000)
            )
                throw Error('Invalid native graphic range');
            return '';
        },
    );
    if ((!ids.size && !scope) || stripped.includes('data-graphic'))
        throw Error('Unknown native graphic structure');
    return stripped;
};
// The closed composition markup: clip and filter definitions, masks and group brackets. Ids carry
// the page, so a page's bytes stay its own. They are checked and removed here; what they enclose
// stays with the leaf grammars. This is paint identity only: nothing here is geometry authority.
window.litrynScopeMarkup = (paint, page) => {
    const number = LITRYN_SCALAR,
        size = LITRYN_SIZE,
        clips = new Set(),
        outsides = new Set(),
        filters = new Set(),
        masks = new Set();
    const own = (id) => {
        if (id.slice(id.lastIndexOf('-') + 1).split('_')[0] !== String(page))
            throw Error('Foreign native scope identity');
        return id;
    };
    let rest = paint.replace(
        /<clipPath id="(litryn-clip-[0-9]+_[0-9]+)">(?:<path d="([^"]*)"( clip-rule="evenodd")?\/>)?<\/clipPath>/g,
        (element, id, path, evenOdd, offset, whole) => {
            // An even-odd clip is an outside stroke's (LANGUAGE §5), defined right before the
            // stroked outline that names it, or a placed SVG's scope's, right before the scope;
            // every other clip is non-zero.
            const after = whole.slice(offset + element.length);
            const scoped = new RegExp(
                '^<g data-scope="1"(?: transform="[^"]*")? clip-path="url\\(#' + id + '\\)"',
            ).test(after);
            if (
                clips.has(own(id)) ||
                (path !== undefined && !litrynPathData(path)) ||
                (evenOdd &&
                    !scoped &&
                    !new RegExp(
                        '^<path data-graphic="1 [0-9]+ 3 [^>]* clip-path="url\\(#' +
                            id +
                            '\\)" pointer-events="none"/>',
                    ).test(after))
            )
                throw Error('Invalid native clip');
            clips.add(id);
            if (evenOdd && !scoped) outsides.add(id);
            return '';
        },
    );
    const channel = (name) =>
        '<feFunc' + name + ' type="linear" slope="(' + number + ')" intercept="(' + number + ')"/>';
    rest = rest.replace(
        new RegExp(
            '<filter id="(litryn-adjust-[0-9]+_[0-9]+)" color-interpolation-filters="sRGB" x="0" y="0" width="1" height="1"><feComponentTransfer>' +
                channel('R') +
                channel('G') +
                channel('B') +
                '</feComponentTransfer></filter>',
            'g',
        ),
        (element, id, ...values) => {
            if (
                filters.has(own(id)) ||
                values[0] !== values[2] ||
                values[2] !== values[4] ||
                values[1] !== values[3] ||
                values[3] !== values[5]
            )
                throw Error('Invalid native adjustment');
            filters.add(id);
            return '';
        },
    );
    if (rest.includes('<clipPath') || rest.includes('<filter'))
        throw Error('Unknown native definition');
    // Brackets balance, a mask holds no text, and every reference names a definition of this page.
    const token = new RegExp(
        '<g data-scope="1"(?: data-figure="[^" ]+ \\d+")?(?: data-object="[^" ]+ \\d+"(?: data-free="(?:move|size)"| data-made="")?)?(?: transform="matrix\\((' +
            number +
            '(?: ' +
            number +
            '){5})\\)")?(?: clip-path="url\\(#(litryn-clip-[0-9]+_[0-9]+)\\)")?(?: mask="url\\(#(litryn-mask-[0-9]+_[0-9]+)\\)")?(?: opacity="(' +
            size +
            ')")?(?: style="mix-blend-mode:(?:multiply|screen|overlay|darken|lighten|color-dodge|color-burn|hard-light|soft-light|difference|exclusion|hue|saturation|color|luminosity)")?>|</g>|<mask id="(litryn-mask-[0-9]+_[0-9]+)" mask-type="alpha" maskUnits="userSpaceOnUse" x="' +
            number +
            '" y="' +
            number +
            '" width="' +
            size +
            '" height="' +
            size +
            '">|</mask>',
        'g',
    );
    const open = [];
    let masked = 0,
        cursor = 0,
        out = '';
    for (const match of rest.matchAll(token)) {
        const text = rest.slice(cursor, match.index);
        // A mask holds no text: its only <use> places a file's picture.
        if (
            masked &&
            (text
                .replace(/<use [^<>]* href="#litryn-image-[0-9a-f]{64}"\/>/g, '')
                .includes('<use') ||
                text.includes('~'))
        )
            throw Error('Native mask holds text');
        out += text;
        cursor = match.index + match[0].length;
        if (match[0] === '</g>') {
            if (open.pop() !== 'g') throw Error('Unbalanced native scope');
        } else if (match[0] === '</mask>') {
            if (open.pop() !== 'mask') throw Error('Unbalanced native mask');
            masked--;
        } else if (match[0].startsWith('<mask')) {
            if (masks.has(own(match[5]))) throw Error('Invalid native mask');
            masks.add(match[5]);
            open.push('mask');
            masked++;
        } else {
            if (
                (match[2] !== undefined && (!clips.has(match[2]) || outsides.has(match[2]))) ||
                (match[3] !== undefined && !masks.has(match[3])) ||
                (match[4] !== undefined && (Number(match[4]) <= 0 || Number(match[4]) > 1)) ||
                match[1]?.split(' ').some((n) => Math.abs(Number(n)) > 1000000)
            )
                throw Error('Invalid native scope');
            open.push('g');
        }
        if (open.length > 64) throw Error('Native scope depth');
    }
    if (open.length) throw Error('Unbalanced native scope');
    out += rest.slice(cursor);
    if (out.includes('data-scope') || out.includes('<mask') || out.includes('<g'))
        throw Error('Unknown native scope structure');
    return { plain: out, filters, clips, outsides };
};
// Closed strike-rule markup: one filled rectangle per tuple, in page inches.
// Rules stay in the skeleton, so any rule change is a visual change.
const litrynRuleMarkup = (paint) => {
    const scalar = '-?(?:0|[1-9][0-9]{0,6})\\.[0-9]{9}';
    const rectangle = new RegExp(
        '^M (' +
            scalar +
            ') (' +
            scalar +
            ') L (' +
            scalar +
            ') \\2 L \\3 (' +
            scalar +
            ') L \\1 \\4 Z$',
    );
    // A rule on text bent onto a path (OUTPUT, Strike rules): its outline, each cluster's
    // part standing as its glyphs do, its top edge and then its bottom edge back.
    const outline = new RegExp(
        '^M ' + scalar + ' ' + scalar + '(?: L ' + scalar + ' ' + scalar + '){3,} Z$',
    );
    // A rule in a gradient (LANGUAGE §5) names a definition this paint holds, which the
    // gradient grammar of the shape markup checks.
    const defined = new Set(
        [
            ...paint.matchAll(
                /<defs><(?:linear|radial)Gradient id="(litryn-gradient-[0-9]+_[0-9]+)"/g,
            ),
        ].map((m) => m[1]),
    );
    // A rule in its own paint (an underline, an overline or a strike drawn as a line) carries
    // its fill, a colour or a gradient's; the text's colour none. Its text's pen strokes its edges.
    const element =
        /<path data-rule="([^"]*)" d="([^"]*)" pointer-events="none"(?: fill="(?:#[0-9a-f]{6}|url\(#(litryn-gradient-[0-9]+_[0-9]+)\))")?(?: stroke="#[0-9a-f]{6}" stroke-width="(?:0|[1-9][0-9]{0,6})\.[0-9]{9}"(?: stroke-linejoin="(?:round|bevel)")?)?\/>/g;
    let count = 0;
    const plain = paint.replace(element, (_, tuple, path, gradient) => {
        if (
            !/^1 (?:0|[1-9][0-9]{0,18}) [1-9][0-9]{0,18}(?: (?:0|-?[1-9][0-9]{0,18})){4}$/.test(
                tuple,
            )
        )
            throw Error('Invalid native rule tuple');
        const f = tuple.split(' ').map(BigInt),
            m = rectangle.exec(path),
            bent = !m && outline.test(path);
        if (
            (!m && !bent) ||
            f.slice(3).some((n) => n > 9223372036854775807n || n < -9223372036854775808n) ||
            f[5] <= f[3] ||
            f[6] <= f[4] ||
            (m && (Number(m[3]) < Number(m[1]) || Number(m[4]) < Number(m[2]))) ||
            (gradient !== undefined && !defined.has(gradient))
        )
            throw Error('Invalid native rule');
        count++;
        return '';
    });
    if (!count || plain.includes('data-rule')) throw Error('Unknown native rule structure');
    return plain;
};
// A glyph run (OUTPUT, Glyph runs): `data-lines` holds per line its line, x, y, cluster
// and logical start (`;` between lines), `data-glyphs` its lines' records (`|` between lines).
// A record is the fifteen exact draw fields (tuple v3's fourteen, then color) comma-separated,
// line, x, y, cluster and logical start relative to the line's header, then a turned glyph's axis
// and shear, a text-stroke's width, colour and join, and a gradient colour's place in the run's
// `data-gradients` (litrynRunGradients); a field equal to the previous record's in
// the line is left empty and trailing empty fields omitted. Only x, y, size and the turn are
// signed. Each draw keeps its decimal fields made absolute again (line, cluster and
// logical start relative to the run, as diagnostics), its outline's producer name
// g<face * 2^32 + glyph> and the paint values derived from them; the integers stay the identity,
// the doubles only paint.
const litrynRunNames = new Map();
// Whether text[from, to) is a draw field: unsigned at most 20 digits, or (signed) at most 19
// digits after an optional minus; no leading zero, no negative zero.
const litrynRunField = (text, from, to, signed) => {
    let i = from;
    if (signed && text.charCodeAt(i) === 45) i++;
    const digits = to - i;
    if (digits <= 0) return false;
    const first = text.charCodeAt(i);
    if (first === 48) return digits === 1 && i === from;
    if (first < 49 || first > 57 || digits > (signed ? 19 : 20)) return false;
    for (let k = i + 1; k < to; k++) {
        const c = text.charCodeAt(k);
        if (c < 48 || c > 57) return false;
    }
    return true;
};
// `text` in memory of its own: a part of a longer text keeps the whole of it, and a line of glyphs
// its page's.
const litrynOwnText = (text) => (' ' + text).slice(1);
// The lines parsed last, by their text, wherever each stands: that text, per record its relative
// fields, outline name, scale and fill, and the outlines they use. A moved line is its earlier
// text, so it is not parsed again. Once the `recent` ones hold as many glyphs as some thirty pages
// they become the `earlier` ones, and those not asked for since go: what is kept is bounded,
// however much is typed.
const LITRYN_LINE_GLYPHS = 100000;
let litrynRecentLines = new Map(),
    litrynEarlierLines = new Map(),
    litrynRecentGlyphs = 0;
const litrynParsedLine = (text) => {
    let line = litrynRecentLines.get(text);
    if (line) return line;
    line = litrynEarlierLines.get(text);
    if (!line) {
        const own = litrynOwnText(text),
            records = litrynLineRecords(own);
        line = { text: own, records, outlines: new Set(records.map(({ id }) => id)) };
    }
    if (litrynRecentGlyphs + line.records.length > LITRYN_LINE_GLYPHS) {
        litrynEarlierLines = litrynRecentLines;
        litrynRecentLines = new Map();
        litrynRecentGlyphs = 0;
    }
    litrynRecentGlyphs += line.records.length;
    litrynRecentLines.set(line.text, line);
    return line;
};
const litrynLineRecords = (text) => {
    const records = [];
    // Fields 15 and 16 are a turned glyph's inline axis, zero (upright) unless written, and 17 and
    // 18 its block axis's shear, zero (a rotation) unless written; 19,
    // 20 and 21 a text-stroke's width (layout units), colour and join, zero (none) unless written;
    // 22 a gradient colour's place in its run's table, one based, zero (none) unless written.
    let previous = [],
        id = null,
        a = 0,
        d = 0,
        b = 0,
        c = 0,
        fill = null,
        stroke = null,
        turn = null,
        strokeKey = null,
        shade = 0;
    const commas = new Int32Array(24);
    for (let at = 0; ; ) {
        let end = text.indexOf(';', at);
        if (end < 0) end = text.length;
        let count = 0;
        for (let k = at; k < end; k++)
            if (text.charCodeAt(k) === 44) {
                if (count === 23) throw Error('Invalid native glyph record');
                commas[count++] = k;
            }
        const fields = end === at ? 0 : count + 1;
        commas[count] = end;
        if (
            fields > 23 ||
            (!records.length &&
                fields !== 15 &&
                fields !== 17 &&
                fields !== 19 &&
                fields !== 22 &&
                fields !== 23) ||
            (fields > 15 && commas[fields - 2] + 1 === end)
        )
            throw Error('Invalid native glyph record');
        const values = records.length ? previous.slice() : [];
        if (!records.length)
            values[15] =
                values[16] =
                values[17] =
                values[18] =
                values[19] =
                values[20] =
                values[21] =
                values[22] =
                    '0';
        let named = !records.length,
            scaled = named,
            colored = named,
            stroked = named,
            shaded = named;
        for (let i = 0, start = at; i < fields; i++) {
            const stop = commas[i];
            if (stop === start) {
                if (!records.length) throw Error('Invalid native glyph record');
            } else {
                if (!litrynRunField(text, start, stop, (i >= 3 && i <= 5) || (i >= 15 && i <= 18)))
                    throw Error('Invalid native glyph field');
                values[i] = text.slice(start, stop);
                if (i === 1 || i === 2) named = true;
                else if (i === 5 || (i >= 8 && i <= 10) || (i >= 15 && i <= 18)) scaled = true;
                else if (i === 14) colored = true;
                else if (i >= 19 && i <= 21) stroked = true;
                else if (i === 22) shaded = true;
            }
            start = stop + 1;
        }
        previous = values;
        if (named) {
            const resource = values[1] + ':' + values[2];
            id = litrynRunNames.get(resource);
            if (id === undefined) {
                // A face value is its face's index, above it a variable face's instance code, which
                // the outline's id carries after `v`, as text_svg's, and from bit 56 the face's
                // role in its text, which names no outline (font_resources.h).
                const face = BigInt(values[1]),
                    index = face & 4294967295n,
                    instance = (face >> 32n) & 16777215n;
                if (index === 0n || face > 18446744073709551615n || BigInt(values[2]) > 4294967295n)
                    throw Error('Invalid native glyph resource');
                id =
                    'g' +
                    ((index << 32n) + BigInt(values[2])).toString() +
                    (instance ? 'v' + instance.toString() : '');
                if (litrynRunNames.size > 65536) litrynRunNames.clear();
                litrynRunNames.set(resource, id);
            }
        }
        if (scaled) {
            const sy = Number(values[5]) / 4294967296 / Number(values[8]);
            const sx = (sy * Number(values[9])) / Number(values[10]),
                tx = Number(values[15]) / 4294967296,
                ty = Number(values[16]) / 4294967296,
                turned = values[15] !== '0' || values[16] !== '0',
                sheared = values[17] !== '0' || values[18] !== '0';
            if (sheared && !turned) throw Error('Invalid native glyph transform');
            // matrix(sx a, sx b, -sy c, -sy d) for the axes (a, b) and (c, d): a rotation to t is
            // matrix(sx tx, sx ty, sy ty, -sy tx); upright, t is (1, 0). The block axis is the
            // rotation's (-ty, tx) plus the shear, as exact integers.
            const minusC = Number(values[16]) - Number(values[17]),
                blockD = Number(values[15]) + Number(values[18]);
            a = turned ? sx * tx : sx;
            b = turned ? sx * ty : 0;
            c = turned ? (sheared ? (sy * minusC) / 4294967296 : sy * ty) : 0;
            d = turned ? (sheared ? (-sy * blockD) / 4294967296 : -sy * tx) : -sy;
            if (
                values[8] === '0' ||
                values[9] === '0' ||
                values[10] === '0' ||
                values[5].startsWith('-') ||
                !(a >= -1000000 && a <= 1000000) ||
                !(d >= -1000000 && d <= 1000000)
            )
                throw Error('Invalid native glyph transform');
        }
        if (scaled) turn = values.slice(15, 19).join();
        if (colored) {
            const color = Number(values[14]);
            if (color > 0x1ffffff) throw Error('Invalid native glyph color');
            fill = color ? '#' + (color & 0xffffff).toString(16).padStart(6, '0') : 'black';
        }
        if (stroked) {
            // A text-stroke's pen is page inches wide, its outline stroked in page space.
            const width = Number(values[19]),
                color = Number(values[20]),
                join = Number(values[21]);
            if (width === 0 ? color !== 0 || join !== 0 : color > 0x1ffffff || join > 2)
                throw Error('Invalid native glyph stroke');
            strokeKey = values.slice(19, 22).join();
            stroke = width
                ? {
                      width: width / 4294967296,
                      color: '#' + (color & 0xffffff).toString(16).padStart(6, '0'),
                      join: ['miter', 'round', 'bevel'][join],
                  }
                : null;
        }
        if (shaded) {
            shade = Number(values[22]);
            if (shade > 65536) throw Error('Invalid native glyph gradient');
        }
        // Its x and y as Numbers, for the exact sum with a header while both are safe.
        records.push({
            id,
            fields: values.slice(0, 15),
            turn,
            strokeKey,
            stroke,
            shade,
            a,
            b,
            c,
            d,
            fill,
            x: Number(values[3]),
            y: Number(values[4]),
        });
        if (end === text.length) break;
        at = end + 1;
    }
    return records;
};
// An exact decimal sum of two canonical integers: by double while both are safe, else BigInt.
const litrynSum = (base, offset) => {
    const x = Number(base),
        y = Number(offset),
        n = x + y;
    return Number.isSafeInteger(x) && Number.isSafeInteger(y) && Number.isSafeInteger(n)
        ? String(n)
        : (BigInt(base) + BigInt(offset)).toString();
};
// litrynSum as a Number: exact while both and the sum are safe integers, else the exact sum rounded
// once, as Number of litrynSum's decimal would be.
const litrynSumNumber = (base, offset) => {
    const x = Number(base),
        y = Number(offset),
        n = x + y;
    return Number.isSafeInteger(x) && Number.isSafeInteger(y) && Number.isSafeInteger(n)
        ? n
        : Number(BigInt(base) + BigInt(offset));
};
// A draw of a line record under its line's header. Its fifteen absolute fields are made when
// first read (a reflow at 550 pages draws over half a million glyphs, mostly only painted or
// compared); two draws of one record differ only in the header's x and y (litrynDrawSame).
class LitrynDraw {
    constructor(record, head, x, y) {
        this.id = record.id;
        this.record = record;
        this.head = head;
        this.matrix = [record.a, record.b, record.c, record.d, x, y];
        this.fill = record.fill;
        this.stroke = record.stroke;
        this.gradient = null;
        this.absolute = null;
    }
    get fields() {
        if (!this.absolute) {
            const fields = this.record.fields.slice(),
                head = this.head;
            fields[0] = litrynSum(head[0], fields[0]);
            fields[3] = litrynSum(head[1], fields[3]);
            fields[4] = litrynSum(head[2], fields[4]);
            fields[11] = litrynSum(head[3], fields[11]);
            fields[12] = litrynSum(head[4], fields[12]);
            this.absolute = fields;
        }
        return this.absolute;
    }
}
// The same paint (every field but line, cluster and logical start, which are diagnostics): of one
// record, the same x and y header; otherwise field by field.
window.litrynDrawSame = (a, b) => {
    if (a === b) return true;
    if (a.id !== b.id) return false;
    if (a.record && a.record === b.record)
        return a.head[1] === b.head[1] && a.head[2] === b.head[2];
    const x = a.fields,
        y = b.fields;
    for (let i = 1; i < 15; i++) if (i !== 11 && i !== 12 && x[i] !== y[i]) return false;
    // A glyph turned on a path paints its direction too, and a stroked
    // glyph its stroke.
    return (
        (a.record?.turn ?? '0,0,0,0') === (b.record?.turn ?? '0,0,0,0') &&
        (a.record?.strokeKey ?? '0,0,0') === (b.record?.strokeKey ?? '0,0,0') &&
        (a.gradient?.key ?? '') === (b.gradient?.key ?? '')
    );
};
// A run's gradient table (OUTPUT, Glyph runs): `;` between shades, each its form (0 linear,
// 1 radial), its geometry in page inches (x1 y1 x2 y2, or cx cy r), its stop count and each
// stop's offset and #rrggbb, space-separated; what a glyph's field 22 names, one based.
const litrynRunGradients = (table) => {
    if (table === undefined) return [];
    const scalar = new RegExp('^' + LITRYN_SCALAR + '$');
    return table.split(';').map((entry) => {
        const parts = entry.split(' ');
        const radial = parts[0] === '1',
            size = radial ? 3 : 4,
            count = Number(parts[size + 1]);
        if (
            (parts[0] !== '0' && !radial) ||
            !(Number.isInteger(count) && count >= 2) ||
            parts.length !== size + 2 + 2 * count ||
            !parts.slice(1, size + 1).every((v) => scalar.test(v) && Math.abs(Number(v)) <= 1000000)
        )
            throw Error('Invalid native glyph gradient');
        const stops = [];
        for (let k = 0; k < count; k++) {
            const offset = parts[size + 2 + 2 * k],
                color = parts[size + 3 + 2 * k];
            if (
                !scalar.test(offset) ||
                !(Number(offset) >= 0 && Number(offset) <= 1) ||
                !/^#[0-9a-f]{6}$/.test(color)
            )
                throw Error('Invalid native glyph gradient');
            stops.push([Number(offset), color]);
        }
        return {
            key: entry,
            radial,
            geometry: parts.slice(1, size + 1).map(Number),
            stops,
        };
    });
};
// A line of a run: its header, what its glyphs' text says, and what they draw. Nothing of it is a
// part of the page's text.
const litrynRunLine = (header, text, gradients) => {
    const own = litrynOwnText(header),
        parsed = litrynParsedLine(text),
        head = own.split(','),
        draws = [];
    if (
        head.length !== 5 ||
        !head.every((field, i) => litrynRunField(field, 0, field.length, i === 1 || i === 2))
    )
        throw Error('Invalid native glyph line');
    const hx = Number(head[1]),
        hy = Number(head[2]);
    for (const record of parsed.records) {
        const sx = hx + record.x,
            sy = hy + record.y,
            x =
                (Number.isSafeInteger(hx) &&
                Number.isSafeInteger(record.x) &&
                Number.isSafeInteger(sx)
                    ? sx
                    : litrynSumNumber(head[1], record.fields[3])) / 4294967296,
            y =
                (Number.isSafeInteger(hy) &&
                Number.isSafeInteger(record.y) &&
                Number.isSafeInteger(sy)
                    ? sy
                    : litrynSumNumber(head[2], record.fields[4])) / 4294967296;
        if (!(x >= -1000000 && x <= 1000000) || !(y >= -1000000 && y <= 1000000))
            throw Error('Invalid native glyph transform');
        const draw = new LitrynDraw(record, head, x, y);
        if (record.shade) {
            draw.gradient = gradients[record.shade - 1];
            if (!draw.gradient) throw Error('Invalid native glyph gradient');
        }
        draws.push(draw);
    }
    return { header: own, parsed, draws };
};
// A run's lines. `was` is the run that stood in its place: a line of it at the same place from the
// run's start, or from its end, with the same header and glyphs is that line still, what it draws
// the very same. A letter typed changes a line or a few.
const litrynRunLines = (headers, text, resources, table, was) => {
    const texts = text.split('|'),
        heads = headers.split(';'),
        gradients = litrynRunGradients(table),
        known = table || was?.table ? [] : (was?.lines ?? []),
        behind = known.length - texts.length;
    if (texts.length !== heads.length || !text) throw Error('Invalid native glyph run');
    return texts.map((glyphs, k) => {
        const line =
            [known[k], known[k + behind]].find(
                (at) => at?.header === heads[k] && at.parsed.text === glyphs,
            ) ?? litrynRunLine(heads[k], glyphs, gradients);
        for (const id of line.parsed.outlines)
            if (!resources.has(id)) throw Error('Missing native outline');
        return line;
    });
};
// Exact visual key plus separately retained current diagnostic values. A page's paint is its
// skeleton, every run replaced by an empty placeholder, and its runs' draws; the skeleton's other
// paint passes the closed grammars above. Run-relative line, cluster and logical start are
// diagnostics: a draw that differs only there paints the same.
// `previous` is what the page painted last, if anything: its lines that stand are taken from it.
window.litrynVisualPaint = (page, resources, previous = null) => {
    const shown = [];
    let written = 0;
    const marked = page.paint.replace(
        /<g data-lines="([0-9,;-]*)"(?: data-gradients="([0-9a-f#.; -]*)")? data-glyphs="([0-9,;|-]*)"\/>/g,
        (element, headers, table, text) => {
            written += headers.length + (table ?? '').length + text.length + 2;
            const was = previous?.shown[shown.length];
            shown.push({ table, lines: litrynRunLines(headers, text, resources, table, was) });
            return '~';
        },
    );
    // Outside runs a <use> only places a file's picture, which the image grammar checks.
    if (
        marked.replace(/<use [^<>]* href="#litryn-image-[0-9a-f]{64}"\/>/g, '').includes('<use') ||
        marked.includes('data-glyphs')
    )
        throw Error('Unknown native draw structure');
    const scoped = /<(?:g |clipPath|mask|filter)/.test(marked);
    const shapes = marked.includes('data-graphic') || marked.includes('data-image');
    const rules = marked.includes('data-rule');
    const scope = scoped
        ? window.litrynScopeMarkup(marked, /data-page="([0-9]+)"/.exec(page.before)?.[1])
        : null;
    const ids = new Set(),
        ruled = rules ? litrynRuleMarkup(scope ? scope.plain : marked) : (scope?.plain ?? marked);
    // Without shapes, a gradient's definitions are its text lines' (litrynRuleMarkup).
    const plain = shapes
        ? litrynGraphicMarkup(litrynImageMarkup(ruled, ids, scope), ids, scope)
        : rules && ruled.includes('Gradient')
          ? litrynGradientMarkup(ruled).defined
          : ruled;
    if (
        !/^(?:<rect class="paper" x="0" y="0" width="(?:0|[1-9][0-9]{0,6})\.[0-9]{9}" height="(?:0|[1-9][0-9]{0,6})\.[0-9]{9}" fill="(?:white|#[0-9a-f]{6})" pointer-events="none"\/>)?$/.test(
            plain.replace(/~/g, ''),
        )
    )
        throw Error('Unknown mixed native paint');
    const runs = shown.map(({ lines }) => lines.flatMap(({ draws }) => draws)),
        draws = runs.flat();
    return {
        skeleton: marked.replace(/~/g, '<g data-glyphs=""/>'),
        shown,
        runs,
        draws,
        keyCodeUnits: marked.length + written,
        viewport: page.before.slice(page.before.indexOf('<s' + 'vg class="page" ')),
    };
};
// Retain only the current page's exact paint and the outlines it used. A candidate may borrow
// this immutable value, never a reader or edit target. Resource namespaces are checked by the
// installer before supplying a previous value.
window.litrynPrepareVisualPaint = (page, resources, previous = null, definitionsKey = null) => {
    const viewport = page.before.slice(page.before.indexOf('<s' + 'vg class="page" '));
    // The verified units prove the paint without joining it. A changed bank
    // needs just the outlines this page drew. The keys belong to the prepared
    // paint itself, even when a pending page spans several publications.
    if (
        previous &&
        viewport === previous.visual.viewport &&
        (window.litrynSameUnits(page.keys, previous.keys) || page.paint === previous.paint)
    ) {
        if (definitionsKey && definitionsKey === previous.definitionsKey) return previous;
        let same = true;
        for (const [id, path] of previous.dependencies) {
            if (resources.get(id) !== path) {
                same = false;
                break;
            }
        }
        if (same) return previous;
    }
    const visual = window.litrynVisualPaint(page, resources, previous?.visual),
        dependencies = new Map();
    for (const { lines } of visual.shown)
        for (const { parsed } of lines)
            for (const id of parsed.outlines) dependencies.set(id, resources.get(id));
    return { paint: page.paint, visual, dependencies, keys: page.keys ?? null, definitionsKey };
};
// The same paint: skeleton, viewport and every draw but its diagnostics, with the same outlines.
window.litrynVisualEqual = (a, b, resources, before) =>
    !!b &&
    a.skeleton === b.skeleton &&
    a.viewport === b.viewport &&
    a.draws.length === b.draws.length &&
    a.draws.every((d, i) => {
        const e = b.draws[i];
        return window.litrynDrawSame(d, e) && resources.get(d.id) === before.get(e.id);
    });
// The native full artifact remains the transfer/cold oracle. Parse only body UI
// and changed paint. JSON is copied verbatim to an inert script node, never fed
// through the HTML tokenizer; executable shell code belongs to the loaded realm.
window.litrynPublicationBody = (html) => {
    if (typeof html !== 'string') throw Error('Invalid publication size');
    const style = html.indexOf('</style>'),
        start = style + 8;
    const marker = '<script type="application/json" id="snapshot">';
    const at = html.indexOf(marker, start),
        end = html.indexOf('</scr' + 'ipt>', at + marker.length);
    if (
        style < 0 ||
        !html.startsWith('<header>', start) ||
        at < start ||
        end < at ||
        !html.slice(start, at).endsWith('</main>') ||
        !html.startsWith('<script>', end + 9)
    )
        throw Error('Invalid native publication sections');
    const body = html.slice(start, at),
        snapshot = html.slice(at + marker.length, end);
    if (body.includes('<script') || snapshot.includes('<'))
        throw Error('Unexpected executable publication section');
    return { body, snapshot };
};
