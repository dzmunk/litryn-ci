import assert from 'node:assert/strict';
import { decodeResponse } from '../apps/editor/host/protocol.mjs';
import { imagePayload, treePayload } from '../apps/editor/host/session.mjs';
import { parseSnapshot, decimalIdentity } from '../apps/editor/src/protocol.ts';

// Independently authored offsets: do not import generated field constants here.
const fixture = () => {
    const bytes = Buffer.alloc(1984 + 3 + 3);
    for (const [word, value] of [
        [0, 35],
        [1, 2],
        [2, 17],
        [3, 9],
        [4, 8],
        [5, 0],
        [6, 1],
        [7, 9],
        [8, 7],
        [12, 9],
        [16, 3],
        [17, 3],
        [20, 9],
        [27, 8],
        [40, 18446744073709551615n],
    ])
        bytes.writeBigUInt64BE(BigInt(value), word * 8);
    bytes.set([0xef, 0xbb, 0xbf], 1984); // exact source bytes are never decoded
    bytes.set(Buffer.from('Aé'), 1987);
    return bytes;
};
const decode = (b) => decodeResponse(b, { protocol: 35, op: 2 });
const r = decode(fixture());
assert.equal(r.document, '17');
assert.equal(r.revision, '8');
assert.equal(r.snapshot, '18446744073709551615');
assert.equal(r.projection, 'Aé');
assert.equal(r.source, '77u/');
assert.equal(r.committed, true);
assert.equal(r.derivedStatus, 9);
assert.equal(r.renderStatus, 9); // committed, not renderable
assert.throws(() => decode(fixture().subarray(0, 1983)), /Truncated/);
assert.throws(() => decode(fixture().subarray(0, 1989)), /Contradictory/);
assert.throws(() => decode(Buffer.concat([fixture(), Buffer.alloc(1)])), /Contradictory/);
for (const [word, value] of [
    [0, 18],
    [1, 3],
    [16, 1048577],
    [46, 65],
    [129, 256],
    [140, 17],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), word * 8);
    assert.throws(() => decode(b), /Contradictory/);
}
for (const [word, value] of [
    [6, 2],
    [14, 3],
    [35, 4],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), word * 8);
    assert.throws(() => decode(b), /boolean|flag/);
}
const badUtf8 = fixture();
badUtf8[1987] = 255;
assert.throws(() => decode(badUtf8), /UTF-8/);
// Words 187-191: continuation outcome 0 ready, 1 unplaceable, 2 limit, 3 search; failing
// flow (all ones: none); composition passes; unplaced stories; frame fit result.
assert.deepEqual(r.flow, { outcome: 'ready', failed: 0, passes: 0, unplaced: 0 });
for (const [value, name] of [
    [1, 'unplaceable'],
    [2, 'limit'],
    [3, 'search'],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), 187 * 8);
    b.writeBigUInt64BE(18446744073709551615n, 188 * 8);
    b.writeBigUInt64BE(2n, 189 * 8);
    assert.deepEqual(decode(b).flow, { outcome: name, failed: null, passes: 2, unplaced: 0 });
}
for (const [word, value] of [
    [187, 4],
    [190, 4097],
    [191, 14],
    [191, 1n << 24n],
]) {
    const b = fixture();
    b.writeBigUInt64BE(BigInt(value), word * 8);
    assert.throws(() => decode(b), /Contradictory/);
}
assert(decimalIdentity('18446744073709551615'));
assert(!decimalIdentity('18446744073709551616'));
const browser = {
    ...r,
    name: 'fixture.litryn',
    nameVersion: '1',
    preview: 'outdated',
    artifact: null,
    protocols: { app: 7 },
};
assert.equal(parseSnapshot(browser).committed, true);
assert.throws(() => parseSnapshot({ ...browser, revision: 8 }), /identity/);
assert.throws(
    () =>
        parseSnapshot({
            ...browser,
            artifact: { url: 'artifact', revision: '8', publication: '1', generation: 1 },
        }),
    /publication/,
);
assert.throws(() => parseSnapshot({ ...browser, protocols: { app: 5 } }), /protocol/);
console.log(
    'PASS independent wire and browser fixtures: exact bytes/u64, framing, identity, limits, flags, UTF-8 and committed render failure',
);

// Independent publishing bytes, authored as header104/page176/story88/frame248/
// style192 literals. graphResponse widens them to the current layout: header 104 words 0-7
// (version to styles), then furniture, instances, graphics and images (authored at 72-96, the
// authored word 64 is always zero), flows, generated frames, owners, nodes, layers, shapes,
// values, bindings and fonts: 168 bytes; page 176: its first 160 bytes, then flow and
// occurrence, then 128 bytes of label and numbering; story 88 flow; frame 248 generated, flow,
// occurrence, tree node and column balance; style 192 its `for:` selector
// (88 bytes, zero: none) and its paragraph box's properties (8 bytes, zero: none). Records after
// the authored 808 bytes are written in the current layout.
// This fixture has no flows.
const NONE = 18446744073709551615n;
const withContinuation = (old, placed) => {
    // A frame record holds its bounds' start too, 16 bytes more (protocol 89), and its
    // first-baseline's length, an exact-inch triple, zero (protocol 113).
    const b = Buffer.alloc(old.length + 64 + 8 + 32 + 96 + 8 + 16 + 24);
    old.copy(b, 0, 0, 64);
    old.copy(b, 64, 72, 104);
    // One owner and one node follow a placed graphic or image: its tree node is required.
    if (placed) {
        b.writeBigUInt64BE(1n, 112);
        b.writeBigUInt64BE(1n, 120);
    }
    old.copy(b, 168, 104, 264);
    old.copy(b, 344, 280, 368);
    old.copy(b, 440, 368, 616);
    // A truncated fixture stays truncated: the decoder must refuse it.
    old.copy(b, 768, 616, Math.min(808, old.length));
    if (old.length > 808) old.copy(b, 1056, 808);
    b.writeBigUInt64BE(1n, 440 + 304 + 8);
    b.writeBigUInt64BE(NONE, 168 + 160);
    b.writeBigUInt64BE(NONE, 344 + 88);
    b.writeBigUInt64BE(NONE, 440 + 256);
    b.writeBigUInt64BE(NONE, 440 + 272);
    // A page record ends with its label and its producer's numbering (protocol 56): the label
    // "1", numbering unset.
    const label = Buffer.alloc(128);
    label.write('1', 0);
    // Then its bleed's right, bottom and left and its slug by edge (protocol 116): seven exact
    // zeros (zero over one).
    const edges = Buffer.alloc(168);
    for (let k = 0; k < 7; ++k) edges.writeBigUInt64BE(1n, k * 24 + 8);
    return old.length >= 104 + 176
        ? Buffer.concat([b.subarray(0, 344), label, edges, b.subarray(344)])
        : b;
};
const graphFixture = () => {
    const b = Buffer.alloc(104 + 176 + 88 + 248 + 192);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), at);
    for (const [at, n] of [
        [0, 1],
        [32, 1],
        [40, 1],
        [48, 1],
        [56, 1],
    ])
        put(at, n);
    b.write('page', 104);
    b.write('story', 280);
    b.write('frame', 368);
    for (const at of [168, 192, 240, 472, 496, 520, 544, 568, 592]) put(at + 8, 1);
    put(168, 8);
    put(192, 10);
    put(352, 1);
    put(448, 18446744073709551615n);
    put(456, 1);
    put(464, 7);
    put(472, 18446744073709551615n);
    put(480, 2);
    put(488, 0);
    put(520, 3);
    put(544, 5);
    b.write('body', 616);
    put(680, 18446744073709551615n);
    put(688, 249);
    put(696, 1);
    put(704, 4);
    put(728, 1);
    put(752, 1);
    put(768, 1);
    put(776, 3);
    put(784, 1);
    put(792, 2);
    put(800, 3);
    return b;
};
// A graph ends with the document's identity and CMYK profile, five zero lengths for none, then its
// layers: a zero count and zero non-printing bits for none; then its baseline grid, increment and
// start each a numerator and a denominator (zero over one: none).
// Then the paper's colour (protocol 116): unset, 0, no name (80 bytes). Then (protocol 123) the
// counts of artworks' inputs and of the values uses give them, zero, and their records.
const gridTail = (increment = [0n, 1n], start = [0n, 1n], inputs = Buffer.alloc(16)) => {
    const tail = Buffer.alloc(32 + 80);
    [...increment, ...start].forEach((word, k) => tail.writeBigUInt64BE(word, k * 8));
    return Buffer.concat([tail, inputs]);
};
const graphResponse = (old, placed = false, grid = gridTail()) => {
    const graph = old.length
        ? Buffer.concat([withContinuation(old, placed), Buffer.alloc(40 + 16), grid])
        : old;
    const b = Buffer.alloc(1984 + graph.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(24n, 8);
    b.writeBigUInt64BE(BigInt(graph.length), 1440);
    graph.copy(b, 1984);
    return b;
};
const placedResponse = (old) => graphResponse(old, true);
const graphDecode = (b) => decodeResponse(b, { protocol: 35, op: 24 });
const graph = graphDecode(graphResponse(graphFixture())).publishing;
assert.equal(graph.pages[0].id, 'page');
{
    // The document's identity and its CMYK profile end the graph: five lengths, then each value
    // padded to eight bytes.
    const identity = Buffer.alloc(40 + 8 + 8 + 16);
    identity.writeBigUInt64BE(1n, 0);
    identity.writeBigUInt64BE(5n, 32);
    identity.write('T', 40);
    identity.write('p.icc', 48);
    const whole = Buffer.concat([withContinuation(graphFixture(), false), identity, gridTail()]);
    const b = Buffer.alloc(1984 + whole.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(24n, 8);
    b.writeBigUInt64BE(BigInt(whole.length), 1440);
    whole.copy(b, 1984);
    assert.deepEqual(graphDecode(b).publishing.identity, {
        title: 'T',
        author: '',
        description: '',
        keywords: '',
        cmykProfile: 'p.icc',
    });
    b.writeBigUInt64BE(9n, 1984 + whole.length - 168); // A title longer than the graph.
    assert.throws(() => graphDecode(b), /Invalid native publishing graph/);
}
{
    // Then the document's layers, bottom first: a count, the non-printing ones' bits, each name.
    const layers = (count, bits, names) => {
        const tail = Buffer.alloc(40 + 16 + names.length * 64);
        tail.writeBigUInt64BE(BigInt(count), 40);
        tail.writeBigUInt64BE(BigInt(bits), 48);
        names.forEach((name, k) => tail.write(name, 56 + k * 64));
        const whole = Buffer.concat([withContinuation(graphFixture(), false), tail, gridTail()]);
        const b = Buffer.alloc(1984 + whole.length);
        b.writeBigUInt64BE(35n, 0);
        b.writeBigUInt64BE(24n, 8);
        b.writeBigUInt64BE(BigInt(whole.length), 1440);
        whole.copy(b, 1984);
        return b;
    };
    assert.deepEqual(graphDecode(layers(2, 2, ['art', 'notes'])).publishing.documentLayers, [
        { name: 'art', nonPrinting: false },
        { name: 'notes', nonPrinting: true },
    ]);
    assert.deepEqual(graphDecode(graphResponse(graphFixture())).publishing.documentLayers, []);
    // Bits past the layers, more than sixteen, a missing name and a bad one all refuse.
    for (const bad of [
        layers(2, 4, ['art', 'notes']),
        layers(17, 0, []),
        layers(2, 0, ['art']),
        layers(1, 0, ['1bad']),
    ])
        assert.throws(() => graphDecode(bad), /Invalid native publishing graph/);
    // The baseline grid, exact; a zero denominator, a zero over two and a missing tail refuse.
    assert.deepEqual(
        graphDecode(graphResponse(graphFixture(), false, gridTail([1n, 6n], [1n, 24n]))).publishing
            .baselineGrid,
        {
            increment: { numerator: '1', denominator: '6' },
            start: { numerator: '1', denominator: '24' },
        },
    );
    for (const grid of [gridTail([1n, 0n]), gridTail([0n, 2n]), Buffer.alloc(0)])
        assert.throws(
            () => graphDecode(graphResponse(graphFixture(), false, grid)),
            /Invalid native publishing graph/,
        );
}
assert.equal(graph.pages[0].written, null);
assert.equal(graph.pages[0].inherits, false);
{
    // A page's written-in-paginate word names a paginate (1 + index), inheritance needs one, and
    // the word after them is its side, 0 none, 1 left or 2 right. This fixture has no paginate.
    const pageWord = (offset, n) => {
        const b = graphResponse(graphFixture());
        b.writeBigUInt64BE(BigInt(n), 1984 + 168 + offset);
        return b;
    };
    assert.equal(graphDecode(pageWord(112, 0)).publishing.pages[0].written, null);
    for (const [offset, n] of [
        [112, 1],
        [120, 1],
        [128, 3],
        // Opened needs a paginate; a blank page with no paginate needs its `@blankN` name.
        [128, 1 << 8],
        [128, 2 << 8],
        [128, 3 << 8],
        // The first page of a spread is one of its pages; no other bit is set.
        [128, (1 << 17) | 2],
        [128, (1 << 18) | 2],
    ])
        assert.throws(() => graphDecode(pageWord(offset, n)), /Invalid native publishing graph/);
    assert.equal(graphDecode(pageWord(128, 2)).publishing.pages[0].side, 'right');
    assert.equal(graphDecode(pageWord(128, 2)).publishing.pages[0].opening, null);
    // A page of a spread, and its first (LANGUAGE_12 §7).
    assert.equal(graphDecode(pageWord(128, 2)).publishing.pages[0].spread, null);
    assert.equal(graphDecode(pageWord(128, (1 << 16) | 2)).publishing.pages[0].spread, 'next');
    assert.equal(graphDecode(pageWord(128, (3 << 16) | 2)).publishing.pages[0].spread, 'first');
    // The blank page before a root spread: no paginate, named `@blankN`, and nothing else.
    const blank = (name) => {
        const b = pageWord(128, (2 << 8) | 2);
        Buffer.alloc(64).copy(b, 1984 + 168);
        b.write(name, 1984 + 168, 'ascii');
        return b;
    };
    const page = graphDecode(blank('@blank1')).publishing.pages[0];
    assert.deepEqual([page.id, page.opening, page.side], ['@blank1', 'blank', 'right']);
    for (const name of ['@blank0', '@blank', 'blank1'])
        assert.throws(() => graphDecode(blank(name)), /Invalid native publishing graph/);
}
assert.equal(graph.stories[0].composer, 'line');
assert.equal(graph.stories[0].style, 0);
assert.deepEqual(graph.styles, [
    {
        id: 'body',
        base: null,
        paragraph: {
            specified: 249,
            lengths: [
                { numerator: '1', denominator: '4', negative: false },
                { numerator: '0', denominator: '1', negative: false },
                { numerator: '0', denominator: '1', negative: false },
            ],
            composer: 'line',
            breakBefore: 'page',
            keepWithNext: true,
            orphans: 2,
            widows: 3,
        },
        for: null,
        box: [],
    },
]);
{
    // Its paragraph box's properties follow the selector: bit k for fill, stroke, corner, inset
    // and box-width; no sixth.
    const boxed = (bits) => {
        const b = graphResponse(graphFixture());
        b.writeBigUInt64BE(BigInt(bits), 1984 + 1064 + 280);
        return b;
    };
    assert.deepEqual(graphDecode(boxed(25)).publishing.styles[0].box, [
        'fill',
        'inset',
        'box-width',
    ]);
    assert.throws(() => graphDecode(boxed(32)), /publishing graph/);
}
{
    // The selector follows the style's paragraph words: command 16 bytes, level, kind 64 bytes.
    const selected = (command, level, kind) => {
        const b = graphResponse(graphFixture());
        b.write(command, 1984 + 1064 + 192, 'latin1');
        b.writeBigUInt64BE(BigInt(level), 1984 + 1064 + 208);
        b.write(kind, 1984 + 1064 + 216, 'latin1');
        return b;
    };
    assert.deepEqual(graphDecode(selected('list', 2, 'numbered')).publishing.styles[0].for, {
        command: 'list',
        level: 2,
        kind: 'numbered',
    });
    assert.deepEqual(graphDecode(selected('caption', 0, '')).publishing.styles[0].for, {
        command: 'caption',
        level: null,
        kind: null,
    });
    for (const [command, level, kind] of [
        ['', 2, ''],
        ['', 0, 'numbered'],
        ['Heading', 1, ''],
        ['heading', 7, ''],
    ])
        assert.throws(() => graphDecode(selected(command, level, kind)), /publishing graph/);
}
{
    // A frame's grow, bits 59 and 60 of its word at 280 (protocol 124): none, down or up; 3 is
    // no word, and a frame with a shape does not grow.
    const grown = (bits) => {
        const b = graphResponse(graphFixture());
        b.writeBigUInt64BE(bits, 1984 + 736 + 280);
        return b;
    };
    assert.equal(graphDecode(grown(0n)).publishing.frames[0].grow, null);
    assert.equal(graphDecode(grown(1n << 59n)).publishing.frames[0].grow, 'down');
    assert.equal(graphDecode(grown(2n << 59n)).publishing.frames[0].grow, 'up');
    assert.throws(() => graphDecode(grown(3n << 59n)), /publishing graph/);
    assert.throws(() => graphDecode(grown((1n << 59n) | (1n << 8n))), /publishing graph/);
}
assert.equal(graph.stories[0].firstFrame, 0);
assert.equal(graph.frames[0].next, null);
assert.deepEqual(graph.frames[0].lengths[0], {
    numerator: '18446744073709551615',
    denominator: '2',
    negative: false,
});
for (const [at, value] of [
    [0, 2],
    [8, 9],
    [32, 33],
    [56, 129],
    [360, 1],
    [680, 0],
    [344, 1],
    [352, 2],
    [432, 1],
    [440, 1],
    [688, 256],
    [688, 0],
    [696, 0],
    [704, 0],
    [712, 1],
    [720, 1],
    [768, 2],
    [776, 6],
    [784, 2],
    [792, 9],
    [800, 9],
    [688, 217],
    [688, 185],
    [688, 121],
    [448, 0],
    [456, 0],
    [456, 17],
    [464, 65536],
    [480, 0],
    [488, 2],
    [176, 2],
    [224, 2],
]) {
    const bytes = graphFixture();
    bytes.writeBigUInt64BE(BigInt(value), at);
    assert.throws(
        () => graphDecode(graphResponse(bytes)),
        /Invalid native publishing graph/,
        `field ${at}`,
    );
}
const badId = graphFixture();
badId[110] = 65;
assert.throws(() => graphDecode(graphResponse(badId)), /publishing graph/);
for (const bytes of [
    graphFixture().subarray(0, 639),
    Buffer.concat([graphFixture(), Buffer.alloc(1)]),
])
    assert.throws(() => graphDecode(graphResponse(bytes)), /publishing graph/);
const unsolicited = graphResponse(graphFixture());
unsolicited.writeBigUInt64BE(2n, 8);
assert.throws(() => decode(unsolicited), /Contradictory/);
const errorGraph = graphResponse(graphFixture());
errorGraph.writeBigUInt64BE(1n, 40);
assert.throws(() => graphDecode(errorGraph), /Contradictory/);
const old = fixture();
old.writeBigUInt64BE(21n, 0);
assert.throws(() => decode(old), /Contradictory/);
console.log(
    'PASS independent publishing wire: exact rationals, closed version/ranges, framing, padding, references and cycle refusal',
);

const missingGraph = graphResponse(Buffer.alloc(0));
assert.throws(() => graphDecode(missingGraph), /Contradictory/);
const negativeGraph = graphFixture();
negativeGraph.writeBigUInt64BE(1n, 488);
assert.throws(() => graphDecode(graphResponse(negativeGraph)), /publishing graph/);

// Extraction response: independently specified word181, UTF-8 tail and unchanged
// semantic bounds. It cannot masquerade as another operation or a failed query.
const extraction = (text = Buffer.from('Bé\nEnd')) => {
    const b = Buffer.alloc(1984 + text.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(30n, 8);
    b.writeBigUInt64BE(BigInt(text.length), 1448);
    text.copy(b, 1984);
    return b;
};
const extractDecode = (b) => decodeResponse(b, { protocol: 35, op: 30 });
assert.equal(extractDecode(extraction()).clipboard, 'Bé\nEnd');
assert.equal(extractDecode(extraction(Buffer.alloc(0))).clipboard, '');
assert.throws(() => extractDecode(extraction(Buffer.from([255]))), /UTF-8/);
for (const [at, value] of [
    [0, 9],
    [40, 1],
    [1448, 65537],
    [1448, 1],
]) {
    const b = extraction();
    b.writeBigUInt64BE(BigInt(value), at);
    assert.throws(() => extractDecode(b), /Contradictory/);
}
const unsolicitedText = extraction();
unsolicitedText.writeBigUInt64BE(2n, 8);
assert.throws(() => decode(unsolicitedText), /Contradictory/);
console.log(
    'PASS independent native extraction wire: exact UTF-8, bounds, operation/status association and old-version refusal',
);

// Repeated text: a furniture record and one instance record per use on a page, literal bytes.
// Instance words: page, item, lengths x, y, width, height (24 bytes each), paint, style.
const decorationFixture = () => {
    const b = Buffer.alloc(808 + 64 + 128);
    graphFixture().copy(b);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), at);
    put(72, 1); // furniture
    put(80, 1); // instances
    b.write('header', 808);
    for (const [j, n] of [
        [0, 2],
        [1, 0],
        [2, 3],
        [3, 1],
    ]) {
        put(872 + 16 + 24 * j, n);
        put(872 + 24 + 24 * j, 1);
    }
    put(872 + 112, 4);
    put(872 + 120, NONE);
    return b;
};
const decorated = graphDecode(graphResponse(decorationFixture())).publishing;
assert.deepEqual(decorated.furniture, [{ id: 'header' }]);
assert.deepEqual(decorated.instances, [
    {
        page: 0,
        item: 0,
        lengths: [2, 0, 3, 1].map((n) => ({
            numerator: String(n),
            denominator: '1',
            negative: false,
        })),
        paint: 4,
        style: null,
    },
]);
assert.equal(decorated.stories.length, 1);
assert.equal(decorated.frames.length, 1, 'repeated text is not an editable source frame');
for (const [at, n] of [
    [72, 129],
    [80, 129],
    [872, 1],
    [880, 1],
    [896, 0],
    [920, 0],
    [944, 0],
    [968, 0],
    [984, 65536],
    [992, 1],
]) {
    const b = decorationFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => graphDecode(graphResponse(b)), /publishing graph/, `instance field ${at}`);
}
// One artwork used twice on a page repeats its text twice: no pair is unique.
const twice = Buffer.concat([decorationFixture(), decorationFixture().subarray(872)]);
twice.writeBigUInt64BE(2n, 80);
assert.equal(graphDecode(graphResponse(twice)).publishing.instances.length, 2);
assert.throws(
    () => graphDecode(graphResponse(decorationFixture().subarray(0, 999))),
    /publishing graph/,
);
console.log(
    'PASS independent repeated-text wire: exact readonly instances, closed indices and quantities, framing',
);

// The page owner and leaf node a placed record names: 120- and 1168-byte literal values.
const NO_INDEX = 18446744073709551615n;
const NODE = 1168;
const putTree = (b, at, kind, id) => {
    const put = (offset, n) => b.writeBigUInt64BE(BigInt(n), at + offset);
    b.write('page', at);
    put(72, NO_INDEX); // flow
    put(88, 1); // end
    b.write(id, at + 120);
    put(120 + 64, kind);
    put(120 + 80, NO_INDEX); // parent
    put(120 + 88, 1); // end
    put(120 + 104, 1); // leaves
};
// Native shape records: independent 384-byte values after all text records; 72 is the kind (0
// rectangle, 1 line, 2 ellipse, 3 path), 240 the derived-extent flag, 248 the outline drawn (0
// none, 1 a declared one named at 256, 2 union, 3 intersect, 4 subtract); 320 whether it strokes,
// 328 how its stroke is written (0 not, 1 a paint, 2 a record, 3 a line's name), 336 its width,
// 360 its cap, join, align, start, end and dash, a byte each from the low one. A drawn shape has
// no id.
const graphicFixture = () => {
    const b = Buffer.alloc(808 + 384 + 120 + NODE);
    graphFixture().copy(b);
    b.writeBigUInt64BE(1n, 88);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), 808 + at);
    put(72, 1);
    for (const [j, n, d, neg] of [
        [0, 3, 1, 0],
        [1, 4, 1, 0],
        [2, 2, 1, 1],
        [3, 1, 1, 0],
        [4, 1, 72, 0],
    ]) {
        put(80 + j * 24, n);
        put(88 + j * 24, d);
        put(96 + j * 24, neg);
    }
    put(200, 10);
    put(208, 20);
    put(216, 30);
    put(224, 4);
    put(320, 1);
    put(336, 1);
    put(344, 72);
    putTree(b, 1192, 2, '');
    return b;
};
const plainStroke = {
    painted: true,
    form: 'none',
    width: { numerator: '1', denominator: '72', negative: false },
    cap: 'butt',
    join: 'miter',
    align: 'center',
    start: 'none',
    end: 'none',
    dash: 'solid',
};
const graphic = graphDecode(placedResponse(graphicFixture())).publishing.graphics[0];
assert.deepEqual(graphic, {
    id: '',
    page: 0,
    shape: 'line',
    outline: '',
    lengths: [
        { numerator: '3', denominator: '1', negative: false },
        { numerator: '4', denominator: '1', negative: false },
        { numerator: '2', denominator: '1', negative: true },
        { numerator: '1', denominator: '1', negative: false },
        { numerator: '1', denominator: '72', negative: false },
    ],
    rgb: [10, 20, 30],
    paint: 4,
    node: 0,
    stroke: plainStroke,
    overprint: 'none',
    ink: 'rgb',
    cmyk: null,
    wrap: 'none',
    wrapSide: 'largest',
    wrapGap: '',
});
{
    // Its text wrap (LANGUAGE_12 §5): bits 16 to 23 of the paint word, none, bounds, jump or
    // jump-column; its side (protocol 92), bits 24 to 31, largest, left, right, towards-spine,
    // away-from-spine or both; its gap (protocol 92), bits 32 to 63: hundredths of a point, or
    // bit 63 alone for a gap by edge.
    const wrapped = graphicFixture();
    wrapped.writeBigUInt64BE(0x02_00_00n, 808 + 368);
    assert.equal(graphDecode(placedResponse(wrapped)).publishing.graphics[0].wrap, 'jump');
    wrapped.writeBigUInt64BE(0x05_01_00_00n, 808 + 368);
    const sided = graphDecode(placedResponse(wrapped)).publishing.graphics[0];
    assert.deepEqual([sided.wrap, sided.wrapSide, sided.wrapGap], ['bounds', 'both', '']);
    wrapped.writeBigUInt64BE((1200n << 32n) | 0x01_01_00_00n, 808 + 368);
    assert.equal(graphDecode(placedResponse(wrapped)).publishing.graphics[0].wrapGap, '12');
    wrapped.writeBigUInt64BE((1n << 63n) | 0x01_01_00_00n, 808 + 368);
    assert.equal(graphDecode(placedResponse(wrapped)).publishing.graphics[0].wrapGap, 'edges');
    // Around its outline (W3, protocol 105): kind 4.
    wrapped.writeBigUInt64BE(0x04_00_00n, 808 + 368);
    assert.equal(graphDecode(placedResponse(wrapped)).publishing.graphics[0].wrap, 'outline');
    for (const value of [0x05_00_00n, 0x06_01_00_00n, (0x8000_0001n << 32n) | 0x01_00_00n]) {
        wrapped.writeBigUInt64BE(value, 808 + 368);
        assert.throws(() => graphDecode(placedResponse(wrapped)), /publishing graph/);
    }
}
{
    // Print colour (LANGUAGE_12 §5): its overprint bits and ink space, then a CMYK ink's shares.
    const inked = graphicFixture();
    inked.writeBigUInt64BE(0x02_02n, 808 + 368);
    inked.writeBigUInt64BE(0x1f40_03e8_0000_07d0n, 808 + 376);
    const decoded = graphDecode(placedResponse(inked)).publishing.graphics[0];
    assert.deepEqual(
        [decoded.overprint, decoded.ink, decoded.cmyk],
        ['stroke', 'cmyk', [8000, 1000, 0, 2000]],
    );
    for (const [at, value] of [
        [368, 0x04n],
        [368, 0x06_00n],
        [368, 0x05_00_00n], // A wrap past outline.
        [368, 0x06_00_00_00n], // A side past both.
        [368, 0xc000_0000_0000_0000n],
        [376, 0x2711_0000_0000_0000n],
    ]) {
        const bad = graphicFixture();
        bad.writeBigUInt64BE(0x02_00n, 808 + 368);
        bad.writeBigUInt64BE(value, 808 + at);
        assert.throws(() => graphDecode(placedResponse(bad)), /Invalid native publishing graph/);
    }
}
// A styled stroke: a record, round caps, bevelled joins, a triangle at the start, an arrow at
// the end, dotted; a line's name.
const styled = graphicFixture();
styled.writeBigUInt64BE(2n, 808 + 328);
styled.writeBigUInt64BE(0x02_01_02_00_02_01n, 808 + 360);
assert.deepEqual(graphDecode(placedResponse(styled)).publishing.graphics[0].stroke, {
    ...plainStroke,
    form: 'record',
    cap: 'round',
    join: 'bevel',
    start: 'triangle',
    end: 'arrow',
    dash: 'dotted',
});
styled.writeBigUInt64BE(3n, 808 + 328);
assert.equal(graphDecode(placedResponse(styled)).publishing.graphics[0].stroke.form, 'named');
for (const [offset, n] of [
    [64, 1],
    [72, 4],
    [96, 2],
    [144, 2],
    [160, 0],
    [168, 2],
    [176, 0],
    [184, 0],
    [192, 1],
    [200, 256],
    [224, 65536],
    [232, 1],
    [240, 2],
    [248, 1],
    [248, 2],
    // A stroke flag, a form, a width and each part's word in range; no align on a line.
    [320, 2],
    [328, 5],
    [336, 0],
    [360, 3],
    [360, 0x300],
    [360, 0x10000],
    [360, 0x5000000],
    [360, 0x500000000],
    [360, 0x40000000000],
    [360, 0x1000000000000],
]) {
    const b = graphicFixture();
    b.writeBigUInt64BE(BigInt(n), 808 + offset);
    assert.throws(
        () => graphDecode(placedResponse(b)),
        /publishing graph/,
        `graphic field ${offset} ${n}`,
    );
}
const namedShape = graphicFixture();
namedShape.write('rule', 808);
assert.throws(() => graphDecode(placedResponse(namedShape)), /publishing graph/, 'a named shape');
const rect = graphicFixture();
rect.writeBigUInt64BE(0n, 880);
rect.writeBigUInt64BE(0n, 952);
rect.writeBigUInt64BE(0n, 984);
rect.writeBigUInt64BE(1n, 992);
assert.equal(graphDecode(placedResponse(rect)).publishing.graphics[0].shape, 'rectangle');
// An ellipse is a box as a rectangle is; a derived shape is no ellipse.
const ellipse = Buffer.from(rect);
ellipse.writeBigUInt64BE(2n, 808 + 72);
assert.equal(graphDecode(placedResponse(ellipse)).publishing.graphics[0].shape, 'ellipse');
const oddEllipse = Buffer.from(ellipse);
oddEllipse.writeBigUInt64BE(1n, 808 + 240);
assert.throws(() => graphDecode(placedResponse(oddEllipse)), /publishing graph/);
// A line's coordinates may leave the page: both its start and its delta carry a sign.
const offPage = graphicFixture();
offPage.writeBigUInt64BE(1n, 808 + 96);
offPage.writeBigUInt64BE(40n, 808 + 128);
assert.deepEqual(graphDecode(placedResponse(offPage)).publishing.graphics[0].lengths[0], {
    numerator: '3',
    denominator: '1',
    negative: true,
});
// A drawn outline's extent is derived: its row holds a placement and no width or height, and
// says which outline it draws.
const shaped = graphicFixture();
shaped.writeBigUInt64BE(0n, 808 + 72);
shaped.writeBigUInt64BE(1n, 808 + 240);
shaped.writeBigUInt64BE(4n, 808 + 248);
for (const [offset, n] of [
    [128, 0],
    [136, 1],
    [144, 0],
    [152, 0],
    [160, 1],
    [176, 0],
    [184, 1],
])
    shaped.writeBigUInt64BE(BigInt(n), 808 + offset);
assert.equal(graphDecode(placedResponse(shaped)).publishing.graphics[0].shape, 'shape');
assert.equal(graphDecode(placedResponse(shaped)).publishing.graphics[0].outline, 'subtract');
const namedOutline = Buffer.from(shaped);
namedOutline.writeBigUInt64BE(1n, 808 + 248);
namedOutline.write('lens', 808 + 256);
assert.equal(graphDecode(placedResponse(namedOutline)).publishing.graphics[0].outline, 'lens');
// A library's outline is drawn by its qualified name.
const libraryOutline = Buffer.from(namedOutline);
libraryOutline.write('house.lens', 808 + 256);
assert.equal(
    graphDecode(placedResponse(libraryOutline)).publishing.graphics[0].outline,
    'house.lens',
);
for (const [outline, name] of [
    [0n, ''],
    [5n, ''],
    [1n, ''],
    [2n, 'lens'],
]) {
    const odd = Buffer.from(shaped);
    odd.writeBigUInt64BE(outline, 808 + 248);
    odd.write(name, 808 + 256);
    assert.throws(() => graphDecode(placedResponse(odd)), /publishing graph/, `outline ${outline}`);
}
// A path is placed as an outline is, its extent its outline's: kind 3 always with the derived
// flag, and no outline row of its own.
const path = Buffer.from(shaped);
path.writeBigUInt64BE(3n, 808 + 72);
path.writeBigUInt64BE(0n, 808 + 248);
assert.equal(graphDecode(placedResponse(path)).publishing.graphics[0].shape, 'path');
const underivedPath = Buffer.from(path);
underivedPath.writeBigUInt64BE(0n, 808 + 240);
assert.throws(() => graphDecode(placedResponse(underivedPath)), /publishing graph/);
// Its row holds no stroke width: that is a line's alone.
const sizedPath = Buffer.from(path);
sizedPath.writeBigUInt64BE(1n, 808 + 176);
assert.throws(() => graphDecode(placedResponse(sizedPath)), /publishing graph/);
const outlinedPath = Buffer.from(path);
outlinedPath.writeBigUInt64BE(2n, 808 + 248);
assert.throws(() => graphDecode(placedResponse(outlinedPath)), /publishing graph/);
const extra = Buffer.concat([graphicFixture(), Buffer.alloc(1)]);
assert.throws(() => graphDecode(placedResponse(extra)), /publishing graph/);
console.log(
    'PASS literal graphic records: signed coordinates and deltas, the shape word, ellipses, paths, drawn outlines and their names, derived extents, closed RGB, unused stroke, framing and no names',
);

// Image graph: independently specified digest bytes and exact native placement. Words: 104 x,
// y, width and height triples, 200 group, 208 specified, 216 parent, 224 paint, 232 node,
// 240 window and 336 placed (four signed triples each), 432 bytes.
const imageFixture = () => {
    const b = Buffer.alloc(808 + 432 + 120 + NODE);
    graphFixture().copy(b);
    b.writeBigUInt64BE(1n, 96);
    const put = (at, n) => b.writeBigUInt64BE(BigInt(n), 808 + at);
    b.write('picture', 808);
    Buffer.from(Array.from({ length: 32 }, (_, i) => i)).copy(b, 880);
    // x 1/3, y 2 and width 4 written; the height follows, and its bytes stay zero.
    for (const [j, n, d] of [
        [0, 1, 3],
        [1, 2, 1],
        [2, 4, 1],
    ]) {
        put(104 + 24 * j, n);
        put(112 + 24 * j, d);
    }
    for (const [at, n] of [
        [200, NONE],
        [208, 1],
        [216, NONE],
        [224, 5],
    ])
        put(at, n);
    // With no group, the window is the image's rectangle, and so is its placement.
    for (const base of [240, 336])
        for (const [j, n, d] of [
            [0, 1, 3],
            [1, 2, 1],
            [2, 4, 1],
            [3, 3, 1],
        ]) {
            put(base + 24 * j, n);
            put(base + 8 + 24 * j, d);
        }
    putTree(b, 1240, 3, 'picture');
    return b;
};
const exact = ([numerator, denominator, negative = false]) => ({
    numerator,
    denominator,
    negative,
});
const pictureRect = [
    ['1', '3'],
    ['2', '1'],
    ['4', '1'],
    ['3', '1'],
].map(exact);
assert.deepEqual(graphDecode(placedResponse(imageFixture())).publishing.images, [
    {
        id: 'picture',
        page: 0,
        digest: '000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f',
        lengths: [...pictureRect.slice(0, 3), null],
        group: null,
        parent: null,
        window: pictureRect,
        placed: pictureRect,
        paint: 5,
        node: 0,
    },
]);
for (const [offset, n] of [
    [64, 1],
    [112, 0],
    [120, 2],
    [152, 0], // A written width is positive.
    [168, 1],
    [176, 1], // An unwritten height has zero bytes.
    [184, 1],
    [200, 0], // A group is the parent, and this image has none.
    [200, 1],
    [208, 0], // Natural size, but a width is written.
    [208, 2],
    [208, 3], // At most one of width and height.
    [216, 0], // Node 0 is the image itself, not a group above it.
    [216, 1],
    [224, 65536],
    [232, 1],
    [248, 0],
    [256, 2],
    [344, 0],
    [352, 2],
]) {
    const b = imageFixture();
    b.writeBigUInt64BE(BigInt(n), 808 + offset);
    assert.throws(
        () => graphDecode(placedResponse(b)),
        /publishing graph/,
        `image field ${offset}`,
    );
}
// Off the page, at its natural size, behind a window and placed through a fit: a negative x,
// no width or height, and signed window and placement.
const windowed = imageFixture();
const putImage = (at, n) => windowed.writeBigUInt64BE(BigInt(n), 808 + at);
putImage(120, 1);
putImage(208, 0);
windowed.fill(0, 808 + 152, 808 + 176);
for (const [base, values] of [
    [
        240,
        [
            [1, 4, 1],
            [0, 1, 0],
            [3, 2, 0],
            [1, 1, 0],
        ],
    ],
    [
        336,
        [
            [1, 2, 1],
            [1, 8, 1],
            [5, 2, 0],
            [5, 4, 0],
        ],
    ],
])
    for (const [j, [n, d, negative]] of values.entries()) {
        putImage(base + j * 24, n);
        putImage(base + 8 + j * 24, d);
        putImage(base + 16 + j * 24, negative);
    }
const windowRow = graphDecode(placedResponse(windowed)).publishing.images[0];
assert.deepEqual(windowRow.lengths, [exact(['1', '3', true]), exact(['2', '1']), null, null]);
assert.deepEqual(
    windowRow.window,
    [
        ['1', '4', true],
        ['0', '1'],
        ['3', '2'],
        ['1', '1'],
    ].map(exact),
);
assert.deepEqual(
    windowRow.placed,
    [
        ['1', '2', true],
        ['1', '8', true],
        ['5', '2'],
        ['5', '4'],
    ].map(exact),
);
// A height alone scales it.
{
    const tall = imageFixture();
    tall.writeBigUInt64BE(2n, 808 + 208);
    tall.copy(tall, 808 + 176, 808 + 152, 808 + 176);
    tall.fill(0, 808 + 152, 808 + 176);
    assert.deepEqual(graphDecode(placedResponse(tall)).publishing.images[0].lengths.slice(2), [
        null,
        exact(['4', '1']),
    ]);
}
// A copy a flow repeats: no tool acts on it, and its window and placement are zero lengths.
{
    const copy = imageFixture();
    copy.fill(0, 808 + 240, 808 + 432);
    for (let j = 0; j < 8; ++j) copy.writeBigUInt64BE(1n, 808 + 248 + 24 * j);
    const row = graphDecode(placedResponse(copy)).publishing.images[0];
    assert.deepEqual(row.window, Array(4).fill(exact(['0', '1'])));
    assert.deepEqual(row.placed, row.window);
}
// The group holding the image alone: node 0 is the group, node 1 the image. The group is what a
// crop or fit edits in place; with an effect it cannot take, only the parent is named.
const holderFixture = (group, parent = 0) => {
    const old = imageFixture();
    const b = Buffer.concat([old, Buffer.alloc(NODE)]);
    const owner = 808 + 432,
        holder = owner + 120,
        leaf = holder + NODE;
    old.copy(b, leaf, holder, holder + NODE);
    b.fill(0, holder, leaf);
    b.write('holder', holder);
    for (const [at, n] of [
        [holder + 64, 0], // kind group
        [holder + 80, NONE], // parent
        [holder + 88, 2], // end
        [holder + 104, 1], // leaves
        [leaf + 80, 0], // parent
        [leaf + 88, 2], // end
        [leaf + 96, 1], // depth
        [owner + 88, 2], // the owner's end
        [808 + 200, group],
        [808 + 216, parent],
        [808 + 232, 1],
    ])
        b.writeBigUInt64BE(BigInt(n), at);
    const response = placedResponse(b);
    response.writeBigUInt64BE(2n, 1984 + 120);
    return response;
};
{
    const held = graphDecode(holderFixture(0)).publishing;
    assert.deepEqual([held.images[0].group, held.images[0].parent, held.images[0].node], [0, 0, 1]);
    assert.equal(held.nodes[0].kind, 'group');
    const wrapped = graphDecode(holderFixture(NONE)).publishing.images[0];
    assert.deepEqual([wrapped.group, wrapped.parent], [null, 0]);
    // A parent other than the group above the image refuses.
    assert.throws(() => graphDecode(holderFixture(NONE, 1)), /publishing graph/);
    assert.throws(() => graphDecode(holderFixture(0, NONE)), /publishing graph/);
}
for (const bytes of [
    imageFixture().subarray(0, 808 + 432 + 120 + 615),
    Buffer.concat([imageFixture(), Buffer.from([0])]),
])
    assert.throws(() => graphDecode(placedResponse(bytes)), /publishing graph/);
const collision = imageFixture();
collision.fill(0, 808, 872);
collision.write('frame', 808);
assert.throws(
    () => graphDecode(placedResponse(collision)),
    /publishing graph/,
    'shared frame/image identity',
);
const imagePadding = imageFixture();
imagePadding[871] = 1;
assert.throws(() => graphDecode(placedResponse(imagePadding)), /publishing graph/);
console.log(
    'PASS independent image wire: exact digest and rationals, signed placement, at most one size, natural size, group and parent, window and placement, framing, ID padding and collisions',
);

// A group node's effect words and matrix, and an artwork owner: literal offsets 128 flags, 136
// non-printing, 144 world, 192 position, 240 origin, 288 rotation, 312 scale, 360 opacity, 384 clip id,
// 448 mask id, 512 inline clip rectangle, 624 layer, 688 children's matrix, 736 box, 784 fit,
// 792 content-align, 800 clip to the box. Shape records follow the layers.
const groupFixture = () => {
    const b = Buffer.alloc(808 + 120 + NODE + 64);
    graphFixture().copy(b);
    const owner = 808;
    const node = owner + 120;
    const put = (at, n) => b.writeBigUInt64BE(BigInt.asUintN(64, BigInt(n)), node + at);
    putTree(b, owner, 0, 'hero');
    b.writeBigUInt64BE(2n, owner + 64); // An artwork owner: no page.
    // Bits 8 to 12: blend mode 2, screen; bit 13 a shadow.
    put(128, 1 | 2 | 8 | 32 | (2 << 8) | (1 << 13));
    put(136, 1);
    for (const [j, v] of [
        [0, 4294967296n],
        [1, -2147483648n],
        [2, 2147483648n],
        [3, 4294967296n],
        [4, -8589934592n],
        [5, 0],
    ])
        put(144 + j * 8, v);
    for (const [at, n, d, negative] of [
        [192, 3, 2, 0],
        [216, 1, 4, 1],
        [288, 15, 1, 1],
        [360, 4, 5, 0],
    ]) {
        put(at, n);
        put(at + 8, d);
        put(at + 16, negative);
    }
    b.write('lens', node + 384);
    b.write('notes', node + 624); // Its document layer.
    for (const [j, v] of [
        [0, 8589934592n],
        [3, 4294967296n],
        [4, -1n],
    ])
        put(688 + j * 8, v);
    for (const [at, n, d] of [
        [736, 2, 1],
        [760, 3, 2],
    ]) {
        put(at, n);
        put(at + 8, d);
    }
    put(784, 3);
    put(792, 6);
    put(800, 1);
    // Its shadow from 808: paint 0xRRGGBB, offset x and y, blur, opacity (LANGUAGE_12 §5).
    put(808, 0x0a141e);
    for (const [at, n, d, negative] of [
        [816, 5, 127, 0],
        [840, 1, 3, 1],
        [864, 10, 127, 0],
        [888, 3, 4, 0],
    ]) {
        put(at, n);
        put(at + 8, d);
        put(at + 16, negative);
    }
    b.write('window', node + NODE);
    return b;
};
const groupBytes = groupFixture();
groupBytes.writeBigUInt64BE(1n, 112);
groupBytes.writeBigUInt64BE(1n, 120);
const groupResponse = (bytes, inputs = Buffer.alloc(16)) => {
    const widened = withContinuation(bytes.subarray(0, 808), false);
    const whole = Buffer.concat([
        widened,
        bytes.subarray(808),
        Buffer.alloc(40 + 16),
        gridTail(undefined, undefined, inputs),
    ]);
    whole.writeBigUInt64BE(1n, 112);
    whole.writeBigUInt64BE(1n, 120);
    whole.writeBigUInt64BE(1n, 136);
    const out = Buffer.alloc(1984 + whole.length);
    out.writeBigUInt64BE(35n, 0);
    out.writeBigUInt64BE(24n, 8);
    out.writeBigUInt64BE(BigInt(whole.length), 1440);
    whole.copy(out, 1984);
    return out;
};
const grouped = graphDecode(groupResponse(groupFixture())).publishing;
// Artworks' inputs (protocol 123): 208 bytes each, the artwork's owner row, the name at 8, the
// kind at 72 (0 length, 1 colour, 2 paint; bit 8 required), the default's text at 80 (128 bytes,
// zero after its end); then 160 bytes for each value a use gives: the use's node, the input's
// row, its start and length in source, its text at 32. The owner is an artwork; a value's node is
// a use of the input's artwork.
{
    const tail = (records, values = []) => {
        const b = Buffer.alloc(16 + records.length * 208 + values.length * 160);
        b.writeBigUInt64BE(BigInt(records.length), 0);
        b.writeBigUInt64BE(BigInt(values.length), 8);
        records.forEach(([owner, name, kind, text], k) => {
            const at = 16 + k * 208;
            b.writeBigUInt64BE(BigInt(owner), at);
            b.write(name, at + 8, 'ascii');
            b.writeBigUInt64BE(BigInt(kind), at + 72);
            b.write(text, at + 80, 'utf8');
        });
        values.forEach(([node, input], k) => {
            const at = 16 + records.length * 208 + k * 160;
            b.writeBigUInt64BE(BigInt(node), at);
            b.writeBigUInt64BE(BigInt(input), at + 8);
        });
        return b;
    };
    const decoded = (records, values) =>
        graphDecode(groupResponse(groupFixture(), tail(records, values))).publishing;
    const two = decoded([
        [0, 'tone', 1, 'navy'],
        [0, 'size', 0, '1in'],
        [0, 'ink', 2 | 256, 'paint'],
    ]);
    assert.deepEqual(two.inputs, [
        { owner: 0, id: 'tone', kind: 'color', required: false, text: 'navy' },
        { owner: 0, id: 'size', kind: 'length', required: false, text: '1in' },
        { owner: 0, id: 'ink', kind: 'paint', required: true, text: 'paint' },
    ]);
    assert.deepEqual(two.useArguments, []);
    assert.deepEqual(grouped.inputs, []);
    for (const [records, values] of [
        [[[1, 'tone', 1, 'navy']], []], // No such owner.
        [[[0, 'tone', 3, 'navy']], []], // No such kind.
        [[[0, 'tone', 1 | 512, 'navy']], []], // Bits above the required flag.
        [[[0, 'Tone!', 1, 'navy']], []], // Not a name.
        [[[0, 'tone', 1, 'navy']], [[0, 0]]], // Node 0 is a group, no use.
        [[[0, 'tone', 1, 'navy']], [[0, 1]]], // No such input.
    ])
        assert.throws(() => decoded(records, values), /publishing graph/);
    // Bytes after a text's end are zero; and the counts cover the rest of the graph exactly.
    const stray = tail([[0, 'tone', 1, 'navy']]);
    stray[16 + 80 + 6] = 1;
    assert.throws(() => graphDecode(groupResponse(groupFixture(), stray)), /publishing graph/);
    const short = tail([[0, 'tone', 1, 'navy']]).subarray(0, 16 + 100);
    assert.throws(() => graphDecode(groupResponse(groupFixture(), short)), /publishing graph/);
    const long = Buffer.concat([tail([[0, 'tone', 1, 'navy']]), Buffer.alloc(8)]);
    assert.throws(() => graphDecode(groupResponse(groupFixture(), long)), /publishing graph/);
}
assert.equal(grouped.owners[0].kind, 'artwork');
assert.equal(grouped.nodes[0].layer, 'notes');
assert.deepEqual(grouped.shapes, [{ id: 'window' }]);
assert.deepEqual(grouped.nodes[0].effects, {
    position: true,
    rotation: true,
    scale: false,
    clip: true,
    mask: false,
    opacity: true,
    matrix: false,
    blend: true,
    shadow: true,
    glow: false,
    feather: false,
});
assert.equal(grouped.nodes[0].nonPrinting, true);
assert.deepEqual(grouped.nodes[0].world, [
    '4294967296',
    '-2147483648',
    '2147483648',
    '4294967296',
    '-8589934592',
    '0',
]);
assert.deepEqual(grouped.nodes[0].values, {
    position: [
        { numerator: '3', denominator: '2', negative: false },
        { numerator: '1', denominator: '4', negative: true },
    ],
    origin: null,
    rotation: { numerator: '15', denominator: '1', negative: true },
    scale: null,
    opacity: { numerator: '4', denominator: '5', negative: false },
    clipId: 'lens',
    maskId: '',
    clipRect: null,
    box: [
        { numerator: '2', denominator: '1', negative: false },
        { numerator: '3', denominator: '2', negative: false },
    ],
    fit: 'stretch',
    contentAlign: 'bottom-left',
    clipBounds: true,
    clipOutline: false,
    blend: 'screen',
    shadow: {
        paint: [10, 20, 30],
        offset: [
            { numerator: '5', denominator: '127', negative: false },
            { numerator: '1', denominator: '3', negative: true },
        ],
        blur: { numerator: '10', denominator: '127', negative: false },
        opacity: { numerator: '3', denominator: '4', negative: false },
    },
    glow: null,
    feather: null,
    wrap: 'none',
    wrapSide: 'largest',
    wrapGap: '',
    arrange: 'none',
    columns: null,
    rows: null,
    gap: null,
    arranged: false,
});
// A group's text wrap (W2c, protocol 96) at 1048, as a graphic's word at 368: kind in bits 16 to
// A group clips by a library's outline, its qualified name; a name of three parts is no id.
{
    const clipped = (name) => {
        const bytes = groupFixture();
        bytes.fill(0, 808 + 120 + 384, 808 + 120 + 448);
        bytes.write(name, 808 + 120 + 384);
        return groupResponse(bytes);
    };
    assert.equal(
        graphDecode(clipped('house.lens')).publishing.nodes[0].values.clipId,
        'house.lens',
    );
    assert.throws(() => graphDecode(clipped('a.house.lens')), /Invalid native publishing graph/);
}
// 23, side in bits 24 to 31, gap in hundredths of a point from bit 32 (bit 63 by edge); nothing
// in bits 0 to 15, no kind past outline (protocol 105), no side past both.
{
    const wrapped = (n) => {
        const bytes = groupFixture();
        bytes.writeBigUInt64BE(n, 808 + 120 + 1048);
        return graphDecode(groupResponse(bytes)).publishing.nodes[0].values;
    };
    const both = wrapped((1n << 16n) | (5n << 24n) | (850n << 32n));
    assert.deepEqual([both.wrap, both.wrapSide, both.wrapGap], ['bounds', 'both', '8.5']);
    assert.equal(wrapped((3n << 16n) | (1n << 63n)).wrapGap, 'edges');
    assert.equal(wrapped(4n << 16n).wrap, 'outline');
    for (const n of [1n, 5n << 16n, 6n << 24n, (1n << 16n) | (1n << 63n) | (1n << 32n)])
        assert.throws(() => wrapped(n), /publishing graph/);
}
// `clip: outline` (protocol 117): 2 in the word at 800, where 1 is `clip: bounds`.
{
    const bytes = groupFixture();
    bytes.writeBigUInt64BE(2n, 808 + 120 + 800);
    const values = graphDecode(groupResponse(bytes)).publishing.nodes[0].values;
    assert.deepEqual([values.clipBounds, values.clipOutline], [false, true]);
}
// A group's arrangement (protocol 117) at 1056: its kind in bits 0 and 1, bit 2 a grid counted by
// rows, bit 3 a node an arrangement moves, a grid's count from bit 16 (exactly a grid's); its gap
// at 1064 when it arranges, zero otherwise; nothing else.
{
    const arranged = (n, gap = 0n) => {
        const bytes = groupFixture();
        bytes.writeBigUInt64BE(n, 808 + 120 + 1056);
        // Its gap, zero when unsaid, is there exactly when it arranges.
        if (gap || n & 3n) {
            bytes.writeBigUInt64BE(gap, 808 + 120 + 1064);
            bytes.writeBigUInt64BE(gap ? 254n : 1n, 808 + 120 + 1072);
        }
        return graphDecode(groupResponse(bytes)).publishing.nodes[0].values;
    };
    const grid = arranged(3n | 4n | (3n << 16n), 5n);
    assert.deepEqual(
        [grid.arrange, grid.columns, grid.rows, grid.gap, grid.arranged],
        ['grid', null, 3, { numerator: '5', denominator: '254', negative: false }, false],
    );
    const row = arranged(1n | 8n);
    assert.deepEqual([row.arrange, row.columns, row.rows, row.arranged], ['row', null, null, true]);
    assert.equal(arranged(3n | (2n << 16n)).columns, 2);
    assert.equal(arranged(8n).arranged, true);
    for (const [n, gap] of [
        [3n, 0n],
        [1n | (2n << 16n), 0n],
        [1n | 4n, 0n],
        [16n, 0n],
        [0n, 5n],
    ])
        assert.throws(() => arranged(n, gap), /publishing graph/);
}
assert.deepEqual(grouped.nodes[0].content, ['8589934592', '0', '0', '4294967296', '-1', '0']);
// Flag 128 marks a use of an artwork; bits 8 to 12 a blend mode, 1 to 15; 13 and 14 a shadow and
// a glow, each with its parts (a glow's here are none); nothing above.
for (const [at, n] of [
    [128, 16 << 8],
    [128, 1 << 16],
    [128, 1 | 2 | 8 | 32 | (2 << 8) | (1 << 13) | (1 << 15)],
    [1032, 3],
    [128, 1 | 2 | 8 | 32 | (2 << 8) | (3 << 13)],
    [128, 1 | 2 | 8 | 32 | (2 << 8)],
    [872, 0],
    [808, 1 << 24],
    [136, 2],
    [296, 0],
    [784, 4],
    [792, 9],
    [800, 3],
]) {
    const bytes = groupFixture();
    bytes.writeBigUInt64BE(BigInt(n), 808 + 120 + at);
    if (at !== 296) assert.throws(() => graphDecode(groupResponse(bytes)), /publishing graph/);
    else assert.equal(graphDecode(groupResponse(bytes)).publishing.nodes[0].values.rotation, null);
}
// A frame node's own paint and corner (LANGUAGE_12 §5), literal offsets 808 fill and 816 stroke
// paint (0 none, 1 written but not as a name, 2-5 black, white, paper, registration, 6 + k shared
// value k), 824 the stroke's form, 832 its width, 856 the corner's form, 864 its top-left radius
// and, from 1088, the other three (protocol 126), 1160 what it takes from its object style (bit 0
// fill, 1 stroke, 2 corner). A group carries none of it.
{
    const framed = (words) => {
        const bytes = groupFixture();
        const at = 808 + 120;
        bytes.writeBigUInt64BE(1n, at + 64); // kind frame
        // A frame has no shadow: its flag and parts go; the box's words are its own.
        bytes.writeBigUInt64BE(1n | 2n | 8n | 32n | (2n << 8n), at + 128);
        bytes.fill(0, at + 808, at + 1032);
        for (const [offset, n] of words) bytes.writeBigUInt64BE(BigInt(n), at + offset);
        return groupResponse(bytes);
    };
    const paint = [
        [808, 2],
        [816, 1],
        [824, 2],
        [832, 1],
        [840, 48],
        [856, 2],
        [864, 1],
        [872, 9],
        [1096, 1],
        [1112, 1],
        [1120, 18],
        [1136, 1],
        [1144, 9],
        [1160, 5],
    ];
    // A frame has no wrap of its own: its word at 1048 stays zero.
    assert.throws(() => graphDecode(framed([[1048, 1 << 16]])), /publishing graph/);
    assert.deepEqual(graphDecode(framed(paint)).publishing.nodes[0].box, {
        fill: { kind: 'named', name: 'black' },
        stroke: { kind: 'written' },
        strokeForm: 'record',
        strokeWidth: { numerator: '1', denominator: '48', negative: false },
        corner: 'record',
        radius: { numerator: '1', denominator: '9', negative: false },
        radii: [
            { numerator: '1', denominator: '9', negative: false },
            { numerator: '0', denominator: '1', negative: false },
            { numerator: '1', denominator: '18', negative: false },
            { numerator: '1', denominator: '9', negative: false },
        ],
        styled: { fill: true, stroke: false, corner: true },
        edges: null,
    });
    assert.deepEqual(graphDecode(framed([])).publishing.nodes[0].box, {
        fill: { kind: 'none' },
        stroke: { kind: 'none' },
        strokeForm: 'none',
        strokeWidth: null,
        corner: 'none',
        radius: null,
        radii: null,
        styled: { fill: false, stroke: false, corner: false },
        edges: null,
    });
    // No shared value 0 here, no fifth stroke form or third corner form, and a stroke has a width;
    // no radius past the first without a corner, no fourth style bit.
    for (const words of [[[808, 6]], [[824, 5]], [[856, 3]], [[816, 2]], [[1096, 1]], [[1160, 8]]])
        assert.throws(() => graphDecode(framed(words)), /publishing graph/);
    // A stroke by edge (LANGUAGE_12 §12): form 4 at 824, then each edge, top, right, bottom and
    // left, 40 bytes from 888: its form (0 not written, 1 a paint, 2 a record, 3 a line's name),
    // its paint as above, and its width when it paints.
    const edged = [
        [816, 1],
        [824, 4],
        [832, 1],
        [840, 72],
        [888, 1],
        [896, 2],
        [904, 1],
        [912, 72],
        [968, 2],
        [976, 3],
        [984, 1],
        [992, 36],
        [1008, 1],
    ];
    assert.deepEqual(graphDecode(framed(edged)).publishing.nodes[0].box.edges, [
        {
            edge: 'top',
            form: 'paint',
            paint: { kind: 'named', name: 'black' },
            width: { numerator: '1', denominator: '72', negative: false },
        },
        { edge: 'right', form: 'none', paint: { kind: 'none' }, width: null },
        {
            edge: 'bottom',
            form: 'record',
            paint: { kind: 'named', name: 'white' },
            width: { numerator: '1', denominator: '36', negative: false },
        },
        { edge: 'left', form: 'paint', paint: { kind: 'none' }, width: null },
    ]);
    // Edges exactly with form 4; a painted edge has a width and an unpainted one none; an edge
    // not written paints nothing; no fourth edge form.
    for (const words of [
        edged.filter(([at]) => at !== 824),
        [[888, 1]],
        [...edged, [928, 1], [936, 2]],
        edged.filter(([at]) => at !== 912),
        [...edged, [936, 2], [952, 1], [960, 72]],
        [...edged, [1008, 4]],
    ])
        assert.throws(() => graphDecode(framed(words)), /publishing graph/);
    assert.equal(grouped.nodes[0].box, undefined);
}
console.log(
    'PASS literal group node: effect flags, closed non-printing word, signed Q31.32 world and children matrix, authored values, box and fit, artwork owner and shape records, and frame paint',
);

// Request bytes, written out by hand: never derived from the encoder under test.
const word = (bytes, at) => bytes.readBigUInt64BE(at);
const zeroLength = [0n, 1n, 0n];
const lengthAt = (bytes, at) => [word(bytes, at), word(bytes, at + 8), word(bytes, at + 16)];
const inch = (numerator, denominator = '1', negative = false) => ({
    numerator,
    denominator,
    negative,
});
const hash = 'ab'.repeat(32);
// id 0, page 64, operation 128, digest 136, x y width height 168, specified 264, fit 272,
// content-align 280, window 288, 384 bytes. Every unused length is 0/1/false.
const unusedWindow = (bytes) => [288, 312, 336, 360].map((at) => lengthAt(bytes, at));
// An image has no id: an existing one is `#N`, a new one has no key.
const imageBytes = imagePayload({
    operation: 'update',
    imageId: '#3',
    pageId: '@body/2',
    digest: hash,
    lengths: [inch('1', '4', true), inch('2'), inch('3'), null],
});
assert.equal(imageBytes.length, 384);
assert.equal(imageBytes.subarray(0, 3).toString(), '#3\0');
assert.equal(imageBytes.subarray(64, 72).toString(), '@body/2\0');
assert.equal(word(imageBytes, 128), 1n);
assert.equal(imageBytes.subarray(136, 168).toString('hex'), hash);
assert.deepEqual(lengthAt(imageBytes, 168), [1n, 4n, 1n]);
assert.deepEqual(lengthAt(imageBytes, 192), [2n, 1n, 0n]);
assert.deepEqual(lengthAt(imageBytes, 216), [3n, 1n, 0n]);
assert.deepEqual(lengthAt(imageBytes, 240), zeroLength);
assert.equal(word(imageBytes, 264), 1n);
assert.equal(word(imageBytes, 272), 0n);
assert.equal(word(imageBytes, 280), 0n);
assert.deepEqual(unusedWindow(imageBytes), Array(4).fill(zeroLength));
// A height alone, a new image with no id, and its PNG after the prefix.
const tallImage = imagePayload({
    operation: 'create',
    imageId: '',
    pageId: 'p',
    digest: hash,
    lengths: [inch('1'), inch('1'), null, inch('2')],
    png: 'AP8N',
});
assert.equal(tallImage.length, 387);
assert.equal(word(tallImage, 128), 0n);
assert.ok(tallImage.subarray(0, 64).every((byte) => byte === 0));
assert.deepEqual(lengthAt(tallImage, 216), zeroLength);
assert.deepEqual(lengthAt(tallImage, 240), [2n, 1n, 0n]);
assert.equal(word(tallImage, 264), 2n);
assert.deepEqual([...tallImage.subarray(384)], [0, 255, 13]);
// Neither size: the natural one.
const naturalImage = imagePayload({
    operation: 'create',
    imageId: '',
    pageId: 'p',
    digest: hash,
    lengths: [inch('1'), inch('1'), null, null],
});
assert.equal(word(naturalImage, 264), 0n);
assert.deepEqual(lengthAt(naturalImage, 216), zeroLength);
// Fit once: the id alone.
const fitOnce = imagePayload({ operation: 'fit-once', imageId: '#4' });
assert.equal(fitOnce.length, 384);
assert.equal(fitOnce.subarray(0, 3).toString(), '#4\0');
assert.equal(word(fitOnce, 128), 2n);
assert.ok(fitOnce.subarray(64, 168).every((byte, i) => byte === 0 || i === 64 + 7));
assert.deepEqual(
    [168, 192, 216, 240].map((at) => lengthAt(fitOnce, at)),
    Array(4).fill(zeroLength),
);
assert.deepEqual(
    [264, 272, 280].map((at) => word(fitOnce, at)),
    [0n, 0n, 0n],
);
assert.deepEqual(unusedWindow(fitOnce), Array(4).fill(zeroLength));
// Crop: the window, and the image's x, y and width, in crop space; no page, digest or size bit.
const crop = imagePayload({
    operation: 'crop',
    imageId: '#3',
    window: [inch('1', '2'), inch('1', '4', true), inch('2'), inch('3', '2')],
    placed: [inch('1', '8', true), inch('0'), inch('4')],
});
assert.equal(crop.length, 384);
assert.equal(word(crop, 128), 3n);
assert.ok(crop.subarray(64, 168).every((byte, i) => byte === 0 || i === 64 + 7));
assert.deepEqual(lengthAt(crop, 168), [1n, 8n, 1n]);
assert.deepEqual(lengthAt(crop, 192), zeroLength);
assert.deepEqual(lengthAt(crop, 216), [4n, 1n, 0n]);
assert.deepEqual(lengthAt(crop, 240), zeroLength);
assert.deepEqual(
    [264, 272, 280].map((at) => word(crop, at)),
    [0n, 0n, 0n],
);
assert.deepEqual(lengthAt(crop, 288), [1n, 2n, 0n]);
assert.deepEqual(lengthAt(crop, 312), [1n, 4n, 1n]);
assert.deepEqual(lengthAt(crop, 336), [2n, 1n, 0n]);
assert.deepEqual(lengthAt(crop, 360), [3n, 2n, 0n]);
// Fit: 0 none, 1 contain, 2 cover, 3 stretch, and a position 0 to 8, row by row; centre (4)
// when none is named, and nothing with none.
const fitBytes = (fit, contentAlign) =>
    imagePayload({
        operation: 'fit',
        imageId: '#3',
        fit,
        ...(contentAlign ? { contentAlign } : {}),
    });
const fitted = fitBytes('cover', 'bottom-left');
assert.equal(word(fitted, 128), 4n);
assert.deepEqual(
    [264, 272, 280].map((at) => word(fitted, at)),
    [0n, 2n, 6n],
);
assert.deepEqual(
    [168, 192, 216, 240].map((at) => lengthAt(fitted, at)),
    Array(4).fill(zeroLength),
);
assert.deepEqual(unusedWindow(fitted), Array(4).fill(zeroLength));
assert.deepEqual(
    [272, 280].map((at) => word(fitBytes('contain'), at)),
    [1n, 4n],
);
assert.deepEqual(
    [272, 280].map((at) => word(fitBytes('stretch', 'top-left'), at)),
    [3n, 0n],
);
assert.deepEqual(
    [272, 280].map((at) => word(fitBytes('none'), at)),
    [0n, 0n],
);
const placing = {
    operation: 'update',
    imageId: '#3',
    pageId: 'p',
    digest: hash,
    lengths: [inch('1'), inch('1'), inch('2'), null],
};
for (const bad of [
    // A name is never an image's; a new one has no key.
    { ...placing, imageId: 'photo' },
    { ...placing, operation: 'create', imageId: 'photo' },
    { ...placing, operation: 'create', imageId: '#3' },
    { operation: 'fit-once', imageId: 'photo' },
    { operation: 'move', imageId: '#3' },
    { operation: 'delete', imageId: '#3' },
    { ...placing, digest: 'ab' },
    { ...placing, lengths: [] },
    // Both sizes: a box is a group's.
    { ...placing, lengths: [inch('1'), inch('1'), inch('2'), inch('2')] },
    { ...placing, lengths: [inch('1'), inch('1'), inch('0'), null] },
    { ...placing, lengths: [inch('1'), inch('1'), inch('2', '1', true), null] },
    { ...placing, window: [inch('0'), inch('0'), inch('1'), inch('1')] },
    { ...placing, fit: 'contain' },
    { operation: 'fit-once', imageId: '#3', pageId: 'p' },
    { operation: 'fit-once', imageId: '' },
    { operation: 'crop', imageId: '#3', window: [inch('1')], placed: [] },
    {
        operation: 'crop',
        imageId: '#3',
        window: [inch('0'), inch('0'), inch('0'), inch('1')],
        placed: [inch('0'), inch('0'), inch('1')],
    },
    {
        operation: 'crop',
        imageId: '#3',
        window: [inch('0'), inch('0'), inch('1'), inch('1')],
        placed: [inch('0'), inch('0'), inch('1')],
        lengths: [],
    },
    { operation: 'fit', imageId: '#3', fit: 'fill' },
    { operation: 'fit', imageId: '#3', fit: 'none', contentAlign: 'top' },
    { operation: 'fit', imageId: '#3', fit: 'cover', contentAlign: 'middle' },
])
    assert.throws(() => imagePayload(bad), /image|object ID/i);
const subject = (name) => {
    const bytes = Buffer.alloc(64);
    bytes.write(name);
    return bytes;
};
const setScale = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'scale',
        value: [
            { numerator: '3', denominator: '2' },
            { numerator: '1', denominator: '2' },
        ],
    },
    [subject('hero')],
);
assert.equal(setScale.length, 8 + 48 + 192 + 160 + 64);
assert.equal(word(setScale, 0), 8n);
const tail = 248;
assert.equal(word(setScale, tail), 2n);
assert.equal(word(setScale, tail + 8), 0n);
assert.deepEqual(lengthAt(setScale, tail + 16), [3n, 2n, 0n]);
assert.deepEqual(lengthAt(setScale, tail + 40), [1n, 2n, 0n]);
assert.equal(setScale.subarray(tail + 160, tail + 164).toString(), 'hero');
const clearClip = treePayload({ action: 'set', ids: ['hero'], field: 'clip', value: null }, []);
assert.equal(word(clearClip, tail), 4n);
assert.equal(word(clearClip, tail + 8), 1n);
const clipRect = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'clip',
        value: { rect: [inch('1', '2', true), inch('0'), inch('2'), inch('3')] },
    },
    [],
);
assert.deepEqual(lengthAt(clipRect, 8), [1n, 2n, 1n]);
assert.deepEqual(lengthAt(clipRect, 32), zeroLength);
assert.deepEqual(lengthAt(clipRect, tail + 64), [2n, 1n, 0n]);
assert.deepEqual(lengthAt(clipRect, tail + 88), [3n, 1n, 0n]);
const named = treePayload({ action: 'set', ids: ['hero'], field: 'mask', value: 'fade' }, []);
assert.equal(word(named, tail), 5n);
assert.equal(named.subarray(184, 189).toString(), 'fade\0');
// Matrix (only cleared) is field 7.
const matrixClear = treePayload({ action: 'set', ids: ['hero'], field: 'matrix', value: null }, []);
assert.equal(word(matrixClear, tail), 7n);
assert.equal(word(matrixClear, tail + 8), 1n);
assert.equal(word(matrixClear, tail + 112), 0n);
// A group's box takes the two length slots; a fit and a position are names, as a clip's `bounds` is.
const boxSet = treePayload(
    { action: 'set', ids: ['hero'], field: 'box', value: [inch('2'), inch('3', '2')] },
    [],
);
assert.equal(word(boxSet, tail), 8n);
assert.deepEqual(lengthAt(boxSet, tail + 64), [2n, 1n, 0n]);
assert.deepEqual(lengthAt(boxSet, tail + 88), [3n, 2n, 0n]);
const fitSet = treePayload({ action: 'set', ids: ['hero'], field: 'fit', value: 'cover' }, []);
assert.equal(word(fitSet, tail), 9n);
assert.equal(fitSet.subarray(184, 190).toString(), 'cover\0');
const alignSet = treePayload(
    { action: 'set', ids: ['hero'], field: 'content-align', value: 'top' },
    [],
);
assert.equal(word(alignSet, tail), 10n);
// A blend mode is a name too: field 11.
const blendSet = treePayload(
    { action: 'set', ids: ['hero'], field: 'blend', value: 'multiply' },
    [],
);
assert.equal(word(blendSet, tail), 11n);
assert.equal(blendSet.subarray(184, 193).toString(), 'multiply\0');
// A shadow's and a glow's parts: fields 12 and 13, `specified` (at tail + 128) the part.
const shadowBlur = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'shadow',
        part: 'blur',
        value: { numerator: '10', denominator: '127' },
    },
    [],
);
assert.equal(word(shadowBlur, tail), 12n);
assert.equal(word(shadowBlur, tail + 128), 2n);
assert.equal(word(shadowBlur, tail + 64), 10n);
const glowPaint = treePayload(
    { action: 'set', ids: ['hero'], field: 'glow', part: 'paint', value: { rgb: [1, 2, 3] } },
    [],
);
assert.equal(word(glowPaint, tail), 13n);
assert.deepEqual(
    [136, 144, 152].map((k) => word(glowPaint, tail + k)),
    [1n, 2n, 3n],
);
// A feather: field 14, its length in the first length slot.
const featherSet = treePayload(
    {
        action: 'set',
        ids: ['hero'],
        field: 'feather',
        value: { numerator: '15', denominator: '127' },
    },
    [],
);
assert.equal(word(featherSet, tail), 14n);
assert.equal(word(featherSet, tail + 64), 15n);
assert.equal(word(featherSet, tail + 72), 127n);
const glowOff = treePayload(
    { action: 'set', ids: ['hero'], field: 'glow', part: 'effect', value: null },
    [],
);
assert.equal(word(glowOff, tail + 8), 1n);
assert.equal(word(glowOff, tail + 128), 4n);
assert.throws(
    () =>
        treePayload({ action: 'set', ids: ['hero'], field: 'glow', part: 'size', value: null }, []),
    /effect part/,
);
assert.throws(
    () =>
        treePayload(
            {
                action: 'set',
                ids: ['hero'],
                field: 'shadow',
                part: 'paint',
                value: { rgb: [256, 0, 0] },
            },
            [],
        ),
    /effect paint/,
);
const boundsSet = treePayload({ action: 'set', ids: ['hero'], field: 'clip', value: 'bounds' }, []);
assert.equal(word(boundsSet, tail), 4n);
assert.equal(boundsSet.subarray(184, 191).toString(), 'bounds\0');
assert.equal(word(treePayload({ action: 'materialize', ids: ['ring'] }, []), 0), 9n);
assert.equal(word(treePayload({ action: 'copy', ids: ['#3'] }, []), 0), 10n);
assert.equal(word(treePayload({ action: 'mask', ids: ['#2'], name: 'fade' }, []), 0), 11n);
assert.equal(word(treePayload({ action: 'page-copy', ids: ['m'], target: 'p' }, []), 0), 12n);
assert.equal(
    word(treePayload({ action: 'detach', ids: [], target: 'p', name: 'band' }, []), 0),
    13n,
);
for (const bad of [
    { action: 'spin', ids: [] },
    { action: 'set', ids: ['g'], field: 'blend', value: 1 },
    { action: 'set', ids: ['g'], field: 'filter', value: 'blur' },
    { action: 'set', ids: ['g'], field: 'output', value: 'draft' },
    { action: 'set', ids: ['g'], field: 'scale', value: [inch('1')] },
    { action: 'override', ids: ['g'], reset: true },
    // There is no override of an artwork's parts: the action is unknown.
    { action: 'instance-override', ids: ['g'], name: 'w', values: { x: inch('1') } },
])
    assert.throws(() => treePayload(bad, []), /page tree|override|occurrence/i);
console.log(
    'PASS literal requests: image 384 bytes, at most one size, Fit once, crop window and placement, fit and content-align; tree 160-byte extension with set (blend among its fields), instance override, reset, materialize, mask, page copy and detach',
);

// A project file's section: header word 183, a digest32 followed by the file's opaque bytes;
// word 182 is the files generation.
const resourceFixture = () => {
    const b = Buffer.alloc(1984 + 35);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(76n, 8);
    b.writeBigUInt64BE(1n, 1456);
    b.writeBigUInt64BE(35n, 1464);
    b.fill(0xab, 1984, 2016);
    b.set([0, 255, 13], 2016);
    return b;
};
const resourceDecode = (b) => decodeResponse(b, { protocol: 35, op: 76 });
assert.deepEqual(resourceDecode(resourceFixture()).resource, {
    sha256: 'ab'.repeat(32),
    bytes: 'AP8N',
});
assert.equal(resourceDecode(resourceFixture()).filesGeneration, 1);
for (const [at, n] of [
    [0, 22],
    [1456, 2 ** 53],
    [1464, 0],
    [1464, 32],
    [1464, 1048609],
    [40, 1],
]) {
    const b = resourceFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => resourceDecode(b), /Contradictory/);
}
assert.throws(() => resourceDecode(resourceFixture().subarray(0, -1)), /Contradictory/);
assert.throws(() => decodeResponse(resourceFixture(), { protocol: 35, op: 2 }), /Contradictory/);
console.log(
    'PASS independent exact file bytes, files generation, identity, version and section framing',
);

// Facts have independent length field184 and versioned opaque bytes, never UTF-8 text.
const factsFixture = () => {
    const b = Buffer.alloc(1984 + 56);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(44n, 8);
    b.writeBigUInt64BE(56n, 1472);
    b.set([76, 84, 70, 49, 76, 69, 0, 0], 1984);
    return b;
};
const factsDecode = (b) => decodeResponse(b, { protocol: 35, op: 44 });
assert.equal(factsDecode(factsFixture()).facts, factsFixture().subarray(1984).toString('base64'));
for (const [at, n] of [
    [0, 23],
    [8, 43],
    [40, 1],
    [1472, 0],
    [1472, 55],
    [1472, 134217729],
]) {
    const b = factsFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => factsDecode(b), /Contradictory/);
}
const unknownFacts = factsFixture();
unknownFacts[1987] = 50;
assert.throws(() => factsDecode(unknownFacts), /facts version/);
assert.throws(() => factsDecode(factsFixture().subarray(0, -1)), /Contradictory/);
assert.throws(() => factsDecode(Buffer.concat([factsFixture(), Buffer.alloc(1)])), /Contradictory/);
console.log(
    'PASS independent facts wire: exact bytes, private/format versions, identity, cap and framing',
);

// Independent preflight v1: header words are version/pages/stories/blocked;
// each story flag is overset(1), unplaced(2), overfull(4), never edit authority.
const preflightFixture = () => {
    const b = Buffer.alloc(1984 + 56);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(45n, 8);
    b.writeBigUInt64BE(56n, 1480);
    for (const [i, v] of [1, 2, 3, 2, 0, 3, 4].entries())
        b.writeBigUInt64BE(BigInt(v), 1984 + i * 8);
    return b;
};
const preflightDecode = (b) => decodeResponse(b, { protocol: 35, op: 45 });
assert.deepEqual(preflightDecode(preflightFixture()).preflight, {
    pages: 2,
    blocked: 2,
    flags: [0, 3, 4],
});
// An empty publication reports zero pages; that is an answer, not a malformed record.
{
    const empty = preflightFixture();
    empty.writeBigUInt64BE(0n, 1992);
    assert.equal(preflightDecode(empty).preflight.pages, 0);
    // A preflight counts every page: no ceiling (ROADMAP D11).
    const long = preflightFixture();
    long.writeBigUInt64BE(1025n, 1992);
    assert.equal(preflightDecode(long).preflight.pages, 1025);
}
for (const [at, n] of [
    [0, 24],
    [8, 44],
    [40, 1],
    [1480, 0],
    [1480, 55],
    [1480, 1057],
    [1984, 2],
    [2000, 0],
    [2000, 4097],
    [2008, 1],
    [2008, 4],
    [2016, 8],
]) {
    const b = preflightFixture();
    b.writeBigUInt64BE(BigInt(n), at);
    assert.throws(() => preflightDecode(b), /Contradictory|preflight/);
}
assert.throws(() => preflightDecode(preflightFixture().subarray(0, -1)), /Contradictory/);
assert.throws(
    () => preflightDecode(Buffer.concat([preflightFixture(), Buffer.alloc(1)])),
    /Contradictory/,
);
for (const op of [46, 47]) {
    const magic = op === 46 ? '%PDF-1.7' : '<svg xml';
    const b = Buffer.alloc(1984 + 10);
    b.writeBigUInt64BE(35n);
    b.writeBigUInt64BE(BigInt(op), 8);
    b.writeBigUInt64BE(10n, 1488);
    b.write(magic, 1984);
    b[1992] = 0;
    b[1993] = 255;
    const decode = (b) => decodeResponse(b, { protocol: 35, op });
    assert.deepEqual(Buffer.from(decode(b).proof, 'base64'), b.subarray(1984));
    for (const [at, n] of [
        [0, 24],
        [8, 45],
        [40, 1],
        [1488, 0],
        [1488, 7],
        [1488, 134217729],
        [1472, 10],
        [1480, 40],
    ]) {
        const bad = Buffer.from(b);
        bad.writeBigUInt64BE(BigInt(n), at);
        assert.throws(() => decode(bad), /Contradictory/);
    }
    const bad = Buffer.from(b);
    bad[1984] = 0;
    assert.throws(() => decode(bad), /proof format/);
    assert.throws(() => decode(b.subarray(0, -1)), /Contradictory/);
    assert.throws(() => decode(Buffer.concat([b, Buffer.alloc(1)])), /Contradictory/);
}
console.log(
    'PASS independent preflight/proof wire: literal flags, versions, exact binary bytes, limits, operation and status association',
);

const proofBrowser = { ...browser, status: 0, proofPublication: '9' };
assert.equal(
    parseSnapshot({ ...proofBrowser, proof: Buffer.from('%PDF-1.7\n').toString('base64') })
        .proofPublication,
    '9',
);
assert.deepEqual(
    parseSnapshot({ ...proofBrowser, preflight: { pages: 2, blocked: 2, flags: [0, 3, 4] } })
        .preflight.flags,
    [0, 3, 4],
);
// Empty source has no pages and a blank page has no stories: both are answers.
// No page or story ceiling (ROADMAP D11).
for (const report of [
    { pages: 0, blocked: 0, flags: [] },
    { pages: 1, blocked: 0, flags: [] },
    { pages: 33, blocked: 0, flags: Array(129).fill(0) },
])
    assert.deepEqual(parseSnapshot({ ...proofBrowser, preflight: report }).preflight, report);
for (const report of [
    { pages: -1, blocked: 0, flags: [0] },
    { pages: 1, blocked: 1, flags: [16] },
    { pages: 1, blocked: 0, flags: [1] },
])
    assert.throws(() => parseSnapshot({ ...proofBrowser, preflight: report }), /preflight/);
for (const proof of ['', '%%%%', 'AAAA=AAA', 'AAAA====', 'YWJjZA='])
    assert.throws(() => parseSnapshot({ ...proofBrowser, proof }), /proof/);
assert.throws(
    () => parseSnapshot({ ...proofBrowser, proofPublication: '18446744073709551616' }),
    /proof publication/,
);
assert.throws(
    () =>
        parseSnapshot({
            ...proofBrowser,
            status: 1,
            proof: Buffer.from('%PDF-1.7').toString('base64'),
        }),
    /proof/,
);
console.log(
    'PASS browser proof observations: exact association, bounded canonical byte envelope and independently specified preflight flags',
);

// Current scoped settings header: literal independent offsets, closed scopes and masks.
const scoped = fixture();
scoped.writeBigUInt64BE(57n, 8);
scoped.writeBigUInt64BE(0n, 40);
scoped.writeBigUInt64BE(2n, 218 * 8);
scoped.writeBigUInt64BE(8n, 219 * 8);
scoped.writeBigUInt64BE(8n, 220 * 8);
scoped.writeBigUInt64BE(1n, 221 * 8);
scoped.writeBigUInt64BE(4n, 226 * 8);
const scopeResult = decodeResponse(scoped, { protocol: 35, op: 57 });
assert.equal(scopeResult.composition.paragraphs, 2);
assert.equal(scopeResult.composition.mixed, 8);
assert.equal(scopeResult.composition.scopes[3], 4);
// Words 223..241 are the 19 field suppliers; 242..246, 198..205, 208 and 209 are reserved zero.
// Words 192..197 are the origins of fields 16 to 18 (the desired values' and the scoring's
// sixteenth on), after the first sixteen's at 81..112.
// Word 206 is a closed tree refusal; word 207 names a refused Open's file, one-based.
{
    // The desired values' and later fields' origins come from their own words.
    const placed = Buffer.from(scoped);
    placed.writeBigUInt64BE(40n, 192 * 8);
    placed.writeBigUInt64BE(44n, 193 * 8);
    placed.writeBigUInt64BE(7n, 196 * 8);
    placed.writeBigUInt64BE(9n, 197 * 8);
    placed.writeBigUInt64BE(3n, 81 * 8);
    placed.writeBigUInt64BE(5n, 82 * 8);
    const c = decodeResponse(placed, { protocol: 35, op: 57 }).composition;
    assert.deepEqual(c.origins[0], { from: 3, to: 5 });
    assert.deepEqual(c.origins[16], { from: 40, to: 44 });
    assert.deepEqual(c.origins[17], { from: 0, to: 0 });
    assert.deepEqual(c.origins[18], { from: 7, to: 9 });
}
// A scope counts every selected paragraph: no ceiling (ROADMAP D11).
{
    const wide = Buffer.from(scoped);
    wide.writeBigUInt64BE(65537n, 218 * 8);
    assert.equal(decodeResponse(wide, { protocol: 35, op: 57 }).composition.paragraphs, 65537);
}
for (const [at, v] of [
    [219, 8388608],
    [220, 8388608],
    [221, 129],
    [222, 2],
    [226, 5],
    [241, 5],
    [242, 1],
    [246, 1],
    [198, 1],
    [206, 99],
    [207, 1],
    // Field 209 is the image refusal (protocol 120): a code outside 3000-3999 is refused.
    [209, 1],
]) {
    const bad = Buffer.from(scoped);
    bad.writeBigUInt64BE(BigInt(v), at * 8);
    assert.throws(
        () => decodeResponse(bad, { protocol: 35, op: 57 }),
        /scope|origin|tree refusal|refused file|image refusal/,
    );
}
{
    // Only a refused operation 86 names a file: one more than its index in the request.
    const opened = fixture();
    opened.writeBigUInt64BE(86n, 8);
    opened.writeBigUInt64BE(3n, 5 * 8);
    opened.writeBigUInt64BE(2n, 207 * 8);
    assert.equal(decodeResponse(opened, { protocol: 35, op: 86 }).refusedFile, 1);
    opened.writeBigUInt64BE(0n, 207 * 8);
    assert.equal(decodeResponse(opened, { protocol: 35, op: 86 }).refusedFile, null);
    for (const [status, op] of [
        [0n, 86],
        [3n, 1],
    ]) {
        const bad = fixture();
        bad.writeBigUInt64BE(BigInt(op), 8);
        bad.writeBigUInt64BE(status, 5 * 8);
        bad.writeBigUInt64BE(1n, 207 * 8);
        assert.throws(() => decodeResponse(bad, { protocol: 35, op }), /refused file/);
    }
}
{
    // Word 208 (protocol 95): a refused command names a visual edit across a table cell's edge.
    const refused = fixture();
    refused.writeBigUInt64BE(3n, 8);
    refused.writeBigUInt64BE(1n, 5 * 8);
    refused.writeBigUInt64BE(1n, 208 * 8);
    assert.equal(decodeResponse(refused, { protocol: 35, op: 3 }).editRefusal, 'cell-boundary');
    refused.writeBigUInt64BE(0n, 208 * 8);
    assert.equal(decodeResponse(refused, { protocol: 35, op: 3 }).editRefusal, null);
    for (const [status, value] of [
        [0n, 1n],
        [1n, 2n],
    ]) {
        const bad = fixture();
        bad.writeBigUInt64BE(3n, 8);
        bad.writeBigUInt64BE(status, 5 * 8);
        bad.writeBigUInt64BE(value, 208 * 8);
        assert.throws(() => decodeResponse(bad, { protocol: 35, op: 3 }), /edit refusal/);
    }
}
assert.throws(() => {
    const bad = fixture();
    bad.writeBigUInt64BE(1n, 218 * 8);
    decode(bad);
}, /scope/);
console.log(
    'PASS independent scoped settings wire: effective scope, mixed masks, range and operation refusal',
);
// Word 247 frames the command schema; only operation 60 may carry those trailing bytes.
const schemaResponse = (op, status = 0n, text = '{"commands":[]}') => {
    const payload = Buffer.from(text);
    const b = Buffer.alloc(1984 + payload.length);
    b.writeBigUInt64BE(35n, 0);
    b.writeBigUInt64BE(BigInt(op), 8);
    b.writeBigUInt64BE(status, 5 * 8);
    b.writeBigUInt64BE(BigInt(payload.length), 247 * 8);
    payload.copy(b, 1984);
    return b;
};
assert.equal(
    decodeResponse(schemaResponse(60), { protocol: 35, op: 60 }).commandSchema,
    '{"commands":[]}',
);
assert.throws(() => decodeResponse(schemaResponse(2), { protocol: 35, op: 2 }), /Contradictory/);
assert.throws(
    () => decodeResponse(schemaResponse(60, 1n), { protocol: 35, op: 60 }),
    /Contradictory/,
);
assert.throws(
    () => decodeResponse(schemaResponse(60, 0n, ''), { protocol: 35, op: 60 }),
    /Contradictory/,
);
console.log('PASS independent command schema wire: framing and operation refusal');
