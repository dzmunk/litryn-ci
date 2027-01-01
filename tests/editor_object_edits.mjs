// An edit of an object changes the source inside that object alone: every option the editor can
// set, on an object of each kind newly drawn in the Blank starter, so that no option is written
// yet. An option the source does not write has no place there, and a plan that took one for it
// would write over the document's first bytes. Each edit is one Undo step, or refuses and changes
// nothing, and none makes a problem but those listed below. What no kind takes is listed too, so a
// refusal stands for a choice.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import {
    FRAME_FIELDS,
    LIMIT,
    TREE_FIELDS,
    VERSION,
} from '../apps/editor/host/protocol_constants.mjs';
import { portableAssets } from './portable_assets.mjs';

const blank = await fs.readFile('examples/starters/blank.litryn', 'utf8');
const png = await fs.readFile('examples/resources/gradient.png');
const digest = '27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019';
const inch = (n, d = 1) => ({
    numerator: String(Math.abs(n)),
    denominator: String(d),
    negative: n < 0,
});
const edges = ['top', 'right', 'bottom', 'left'];
const corners = ['top-left', 'top-right', 'bottom-right', 'bottom-left'];

// What each field takes, by the protocol's own lists of them (apps/editor/src/protocol.ts): a
// field added there and not here fails below. A value is the one written, or the rest of a change.
const boxValues = {
    fill: ['white', 'none'],
    stroke: ['white', 'none'],
    'stroke-width': ['2'],
    corner: ['4', '0', ...corners.map((corner) => ({ value: '4', corner }))],
    'edge-paint': edges.flatMap((edge) => ['white', 'none'].map((value) => ({ value, edge }))),
    'edge-width': edges.map((edge) => ({ value: '2', edge })),
    inset: [{ value: '4', style: true }],
    'box-width': [{ value: 'text', style: true }],
    shape: ['dot', 'along:dot', 'none'],
    'path-side': ['bottom'],
    'path-align': ['center'],
    'path-effect': ['skew'],
    'vertical-align': ['center', 'top'],
    'first-baseline': ['cap-height', 'ascent', '12'],
    'column-rule': ['black', 'none'],
};
const strokeValues = {
    width: ['2', '1'],
    dash: ['dashed', 'solid'],
    cap: ['round', 'butt'],
    join: ['round', 'miter'],
    position: ['inside', 'center'],
    start: ['arrow', 'none'],
    end: ['arrow', 'none'],
    overprint: ['fill', 'stroke', 'both', 'none'],
    cmyk: ['80 10 0 20'],
};
const treeValues = {
    position: [[inch(1), inch(1)]],
    rotation: [inch(30)],
    scale: [[inch(2), inch(2)]],
    origin: [[inch(1), inch(1)]],
    clip: ['bounds', 'dot', { rect: [inch(0), inch(0), inch(1), inch(1)] }],
    mask: ['mark'],
    opacity: [inch(1, 2)],
    matrix: [],
    box: [[inch(2), inch(2)]],
    fit: ['contain'],
    'content-align': ['top'],
    blend: ['multiply'],
    shadow: ['paint', 'offset', 'blur', 'opacity', 'effect'].map((part) => ({ part })),
    glow: ['paint', 'blur', 'opacity', 'effect'].map((part) => ({ part })),
    feather: [inch(1, 8)],
    wrap: ['bounds', 'jump', 'jump-column', 'outline', 'none'],
    'wrap-gap': ['6pt', '0pt', ...edges.map((edge) => ({ edge, value: '3pt' }))],
    'wrap-side': ['left', 'both'],
    'wrap-ignore': [true],
    alt: ['South coast', ''],
    skew: [
        [inch(10), inch(0)],
        [inch(10), inch(1, 2)],
    ],
    arrange: ['row'],
    columns: [inch(3)],
    rows: [inch(3)],
    gap: [inch(1, 8)],
    style: ['styled'],
    route: ['elbow', 'straight'],
    'turn-at': ['5mm'],
    corner: ['2mm'],
    'label-at': ['20%', '5mm'],
    'label-side': ['center'],
    'label-style': ['small'],
    label: [true],
    'auto-size': ['width', 'height', 'both', 'none'],
    grow: ['up'],
};
const partValue = { paint: 'black', offset: [inch(1, 8), inch(1, 8)], blur: inch(1, 8) };
const frameValues = {
    x: 2,
    y: 2,
    width: 4,
    height: 4,
    'inset-top': 1 / 8,
    'inset-right': 1 / 8,
    'inset-bottom': 1 / 8,
    'inset-left': 1 / 8,
    gutter: 1,
};
const flowLengths = [
    'width',
    'height',
    'gutter',
    ...edges.flatMap((e) => [`margin.${e}`, `bleed.${e}`]),
];

/** The changes to one object, each as `[name, kind, body]`. */
const boxEdits = (box) =>
    Object.entries(boxValues).flatMap(([field, values]) =>
        values
            .map((v) => (typeof v === 'string' ? { value: v } : v))
            .filter((v) => !v.style)
            .map((v) => [
                `box ${field}${v.edge ? ' ' + v.edge : ''}${v.corner ? ' ' + v.corner : ''} ${v.value}`,
                'box-edit',
                { box, field, ...v },
            ]),
    );
const strokeEdits = (graphic) =>
    Object.entries(strokeValues).flatMap(([part, values]) =>
        values.map((value) => [`line ${part} ${value}`, 'graphic-line', { graphic, part, value }]),
    );
/** A tree value as an edit's name says it: a wrap's by what is chosen. */
const saidOf = (field, value) =>
    value === null
        ? 'removed'
        : value.edge
          ? `${value.edge} ${value.value}`
          : /^(wrap|auto-size)/.test(field) && typeof value === 'string'
            ? value
            : 'set';
const treeEdits = (id) => [
    ...Object.entries(treeValues).flatMap(([field, values]) =>
        (['rotation', 'scale', 'opacity', 'blend', 'feather', 'shadow', 'glow'].includes(field)
            ? ['set', 'transform']
            : ['set']
        ).flatMap((action) =>
            [...values, null].map((value) => {
                const part =
                    value?.part ?? (field === 'shadow' || field === 'glow' ? 'effect' : null);
                return [
                    `tree ${action} ${field}${value?.part ? ' ' + part : ''} ${saidOf(field, value)}`,
                    'page-tree',
                    {
                        action,
                        ids: [id],
                        field,
                        ...(part ? { part } : {}),
                        ...(value?.edge ? { edge: value.edge } : {}),
                        value: value?.part
                            ? part === 'effect' || (partValue[part] ?? inch(1, 2))
                            : (value?.value ?? value),
                    },
                ];
            }),
        ),
    ),
    ['tree rename', 'page-tree', { action: 'rename', ids: [id], name: 'renamed' }],
    ['tree translate', 'page-tree', { action: 'translate', ids: [id], dx: inch(1), dy: inch(1) }],
];
const pageOf = (graph, object) => graph.pages[object.page].id;
const keyOf = (object) => object.id || `#${object.node}`;
const graphicEdits = (graph, g) => [
    // A path, a declared outline and a union have no lengths of their own to send.
    ...(['rectangle', 'ellipse', 'line'].includes(g.shape)
        ? [0, 1, 2, 3, ...(g.shape === 'line' ? [4] : []), 'colour'].map((which) => [
              `graphic ${which === 'colour' ? which : 'length ' + which}`,
              'graphic-edit',
              {
                  operation: 'update',
                  graphicId: keyOf(g),
                  pageId: pageOf(graph, g),
                  shape: g.shape,
                  lengths: g.lengths.map((q, i) =>
                      i === which ? inch(5) : { negative: false, ...q },
                  ),
                  rgb: which === 'colour' ? [10, 20, 30] : g.rgb,
              },
          ])
        : []),
    ...['white', 'none'].map((color) => [
        `paint ${color}`,
        'graphic-paint',
        { graphic: keyOf(g), color },
    ]),
    ...strokeEdits(keyOf(g)),
    ...boxEdits(keyOf(g)),
    ...treeEdits(keyOf(g)),
];
const frameEdits = (graph) => {
    const frame = graph.frames.find((f) => graph.pages[f.page]?.id === 'sheet');
    return [
        ...Object.entries(frameValues).map(([field, n]) => [
            `frame ${field}`,
            'frame-geometry',
            { frame: frame.id, values: { [field]: n < 1 ? inch(1, 1 / n) : inch(n) }, unit: 'in' },
        ]),
        [
            'frame columns',
            'frame-properties',
            { frame: frame.id, columns: 2, columnBalance: false },
        ],
        ['frame balance', 'frame-properties', { frame: frame.id, columns: 1, columnBalance: true }],
        ...boxEdits(frame.id),
        ...treeEdits(frame.id),
    ];
};
const imageEdits = (graph) => {
    const image = graph.images[0];
    const imageId = `#${image.node}`;
    const update = { operation: 'update', imageId, pageId: 'sheet', digest };
    return [
        ...['contain', 'cover', 'stretch', 'none'].map((fit) => [
            `image fit ${fit}`,
            'image-edit',
            { operation: 'fit', imageId, fit },
        ]),
        ['image fit once', 'image-edit', { operation: 'fit-once', imageId }],
        [
            'image crop',
            'image-edit',
            {
                operation: 'crop',
                imageId,
                window: [0, 0, 1, 1].map((n) => inch(n)),
                placed: [0, 0, 2].map((n) => inch(n)),
            },
        ],
        ...[
            ['x', [inch(2), inch(1), inch(3), null]],
            ['width', [inch(1), inch(1), inch(4), null]],
            ['height', [inch(1), inch(1), null, inch(2)]],
            ['natural size', [inch(1), inch(1), null, null]],
        ].map(([name, lengths]) => [`image ${name}`, 'image-edit', { ...update, lengths }]),
        [
            'copy picture',
            'page-tree',
            { action: 'copy', ids: [imageId], dx: inch(1, 4), dy: inch(1, 4) },
        ],
        ...treeEdits(imageId),
    ];
};
const groupEdits = (graph) => treeEdits(`#${graph.graphics[0].node - 1}`);
const useEdits = (graph) => {
    const node = graph.nodes.findIndex((n) => n.kind === 'instance');
    return [
        ['use input', 'use-input', { use: `#${node}`, input: 'ink', expression: 'white' }],
        ['use input default', 'use-input', { use: `#${node}`, input: 'ink', expression: '' }],
        ...treeEdits(`#${node}`),
    ];
};
// Of an object in text: what its Properties write (ui/properties/in_text_properties.ts), and what a
// drag and a figure's fields do.
const textValues = {
    anchor: ['above', 'top', 'bottom', 'outside', 'inside', 'inline', 'free'],
    x: ['9pt'],
    y: ['9pt'],
    width: ['9pt'],
    height: ['9pt'],
    fill: ['white', 'none'],
    stroke: ['white', 'none'],
    wrap: ['bounds', 'jump', 'jump-column', 'outline', 'none'],
    'wrap-side': ['left', 'both'],
    'wrap-gap': ['6pt', '0pt'],
    'wrap-gap.left': ['3pt'],
    route: ['elbow', 'straight'],
    'turn-at': ['5mm'],
    corner: ['2mm'],
    'label-at': ['20%', '5mm'],
    'label-side': ['center'],
    'label-style': ['small'],
    label: ['true'],
};
const figureValues = {
    width: '3in',
    height: '3in',
    alt: '"A mark"',
    label: 'marked',
    anchor: 'top',
    align: 'end',
    span: 'all',
};
const inText = (offered) => (graph) => {
    const of = { story: graph.stories[0].id, figure: 0 };
    return [
        ...offered.flatMap((name) =>
            [...textValues[name], ''].map((value) => [
                `text ${name} ${value || 'removed'}`,
                'text-object-set',
                { ...of, options: [[name, value]] },
            ]),
        ),
        ...[0, 5, 6, 9, 10, 21, 42, 58].map((grip) => [
            `text drag ${grip}`,
            'free-move',
            { ...of, grip, dx: LIMIT.steps / 4, dy: LIMIT.steps / 4, given: 'dragged' },
        ]),
        ...Object.entries(figureValues).flatMap(([field, value]) =>
            [value, ''].map((v) => [
                `figure ${field} ${v ? 'set' : 'removed'}`,
                'figure-set',
                { figure: 0, field, value: v },
            ]),
        ),
        ...graph.graphics.slice(0, 1).flatMap((g) => graphicEdits(graph, g)),
    ];
};
const ownerEdits = (owner) => [
    ...['roman', 'none', ''].map((value) => [
        `numbering ${value || 'removed'}`,
        'page-numbering',
        { owner, field: 'numbering', value },
    ]),
    ...['3', ''].map((value) => [
        `start ${value || 'removed'}`,
        'page-numbering',
        { owner, field: 'start', value },
    ]),
    ...[['mark'], []].map((decorations) => [
        `decorations ${decorations.length}`,
        'owner-decorations',
        { owner, decorations },
    ]),
];
const flowEdits = () => [
    ...flowLengths.map((field) => [
        `flow ${field}`,
        'flow-set',
        {
            flow: 'text',
            field,
            // A margin of 1in is its default, which is not written.
            value: {
                numerator: field === 'width' || field === 'height' ? '9' : '1',
                denominator: field.startsWith('margin.') ? '2' : '1',
            },
            unit: 'in',
        },
    ]),
    ['flow columns', 'flow-set', { flow: 'text', field: 'columns', columns: 2 }],
    ['flow size', 'flow-set', { flow: 'text', field: 'size', columns: 3 }],
    ['flow size removed', 'flow-set', { flow: 'text', field: 'size', columns: 0 }],
    ['flow balance', 'flow-set', { flow: 'text', field: 'column-balance', balance: true }],
    ['flow unbalanced', 'flow-set', { flow: 'text', field: 'column-balance', balance: false }],
    ...ownerEdits('text'),
];

// How each kind comes to be in the Blank starter, what it is called in the source, and its edits.
const lengths = (...n) => n.map((v) => inch(v));
const drawn = (shape, l, pageId = 'sheet') => [
    'graphic-edit',
    { operation: 'create', graphicId: '', pageId, shape, lengths: l, rgb: [0, 0, 0] },
];
const shapeEdits = (graph) => graphicEdits(graph, graph.graphics[0]);
const typed = (text, into = 'sheet') => ({ typed: text, into });
const kinds = {
    rectangle: { make: [drawn('rectangle', lengths(1, 1, 3, 2, 0))], edits: shapeEdits },
    'rectangle with a name': {
        make: [typed('\\rectangle(box, x: 1in, y: 1in, width: 3in, height: 2in)')],
        name: 'rectangle',
        edits: shapeEdits,
    },
    ellipse: { make: [drawn('ellipse', lengths(1, 1, 3, 2, 0))], edits: shapeEdits },
    line: {
        make: [drawn('line', [...lengths(1, 1, 3, 2), inch(1, 72)])],
        edits: shapeEdits,
    },
    'tied line': {
        make: [
            typed(
                '\\rectangle(a, width: 1in, height: 1in)\\rectangle(b, x: 3in, width: 1in, height: 1in)' +
                    '\\rectangle(c, y: 3in, width: 1in, height: 1in)' +
                    '\\line(from: a, to: b, route: elbow){yes}',
            ),
        ],
        name: 'line',
        edits: (graph) => {
            const line = graph.graphics.find((g) => g.shape === 'line');
            const ids = [keyOf(line)];
            const [near, far] = [
                [inch(1), inch(5)],
                [inch(6), inch(7)],
            ];
            return [
                ...graphicEdits(graph, line),
                ['tie start', 'page-tree', { action: 'tie', ids, from: 'c.bottom' }],
                ['tie both', 'page-tree', { action: 'tie', ids, from: 'b', to: 'a.left' }],
                ['tie start at a place', 'page-tree', { action: 'tie', ids, from: near }],
                ['tie end at a place', 'page-tree', { action: 'tie', ids, to: far }],
                ['tie neither', 'page-tree', { action: 'tie', ids, from: near, to: far }],
            ];
        },
    },
    path: { make: [typed('\\path{\\to(x: 1in, y: 1in)}')], edits: shapeEdits },
    'declared outline': { make: [typed('\\dot')], name: 'dot', edits: shapeEdits },
    'declared rectangle': { make: [typed('\\plate')], name: 'plate', edits: shapeEdits },
    union: { make: [typed('\\union{\\dot \\dot(x: 1in)}')], edits: shapeEdits },
    frame: {
        make: [
            [
                'frame-create',
                {
                    pageId: 'sheet',
                    story: '',
                    after: '',
                    values: {
                        x: inch(1),
                        y: inch(1),
                        width: inch(3),
                        height: inch(2),
                        'inset-top': inch(0),
                        'inset-right': inch(0),
                        'inset-bottom': inch(0),
                        'inset-left': inch(0),
                        gutter: inch(0),
                    },
                    columns: 1,
                },
            ],
        ],
        edits: frameEdits,
    },
    image: {
        make: [
            [
                'image-edit',
                {
                    operation: 'create',
                    imageId: '',
                    pageId: 'sheet',
                    digest,
                    lengths: [inch(1), inch(1), inch(3), null],
                    png: png.toString('base64'),
                },
            ],
        ],
        edits: imageEdits,
    },
    // Objects with the one option another depends on: a path's side, a wrap's gap, a grid's gap.
    'frame on a path': {
        make: [typed('\\frame(frame1, along: dot){}')],
        name: 'frame',
        edits: frameEdits,
    },
    'frame with a stroke': {
        make: [typed('\\frame(frame1, width: 3in, height: 2in, stroke: black){}')],
        name: 'frame',
        edits: frameEdits,
    },
    'frame as large as its text': {
        make: [typed('\\frame(frame1, x: 1in, y: 1in){Some text}')],
        name: 'frame',
        edits: frameEdits,
    },
    'ellipse text wraps round': {
        make: [typed('\\ellipse(width: 1in, height: 1in, wrap: bounds)')],
        name: 'ellipse',
        edits: shapeEdits,
    },
    'group text wraps round': {
        make: [
            typed(
                '\\group(width: 2in, height: 2in, wrap: bounds){\\rectangle(width: 1in, height: 1in)}',
            ),
        ],
        name: 'group',
        edits: groupEdits,
    },
    'group set as a grid': {
        make: [typed('\\group(arrange: grid, columns: 2){\\rectangle(width: 1in, height: 1in)}')],
        name: 'group',
        edits: groupEdits,
    },
    group: {
        make: [typed('\\group{\\rectangle(width: 1in, height: 1in)}')],
        edits: groupEdits,
    },
    mark: {
        make: [['use-place', { artwork: 'mark', pageId: 'sheet', inputs: [] }]],
        edits: useEdits,
    },
    // Drawn over a paginate's text (EDITOR_APP "Drawing on a paginate's page").
    'rectangle free in text': {
        make: [typed('Words', 'text'), drawn('rectangle', lengths(1, 1, 3, 2, 0), '@text/1')],
        name: 'rectangle',
        first: true,
        edits: inText(Object.keys(textValues)),
    },
    'rectangle text wraps in text': {
        make: [
            typed(
                '\\rectangle(anchor: free, x: 1in, width: 1in, height: 1in, wrap: bounds)\n\nWords',
                'text',
            ),
        ],
        name: 'rectangle',
        first: true,
        edits: inText(['wrap', 'wrap-side', 'wrap-gap', 'wrap-gap.left']),
    },
    'line in text': {
        make: [typed('\\line(anchor: above, to: (x: 1in, y: 1in)){yes}\n\nWords', 'text')],
        name: 'line',
        first: true,
        edits: inText([
            'route',
            'turn-at',
            'corner',
            'label-at',
            'label-side',
            'label-style',
            'label',
            'anchor',
            'stroke',
            'wrap',
        ]),
    },
    'group in text': {
        make: [
            typed('\\group(anchor: above){\\rectangle(width: 1in, height: 1in)}\n\nWords', 'text'),
        ],
        name: 'group',
        first: true,
        edits: inText(['anchor', 'x', 'y', 'wrap']),
    },
    'use in text': {
        make: [typed('\\mark(anchor: above, width: 2in)\n\nWords', 'text')],
        name: 'mark',
        first: true,
        edits: inText(['anchor', 'x', 'y', 'width', 'height', 'wrap']),
    },
    'figure in text': {
        make: [typed('\\figure{\\group{\\rectangle(width: 1in, height: 1in)}}', 'text')],
        name: 'figure',
        first: true,
        edits: inText([]),
    },
    page: { make: [], edits: () => ownerEdits('sheet') },
    paginate: { make: [], first: true, edits: flowEdits },
};

// Every field the protocol has is above (apps/editor/src/protocol.ts), every tree field the
// engine has (litryn_publishing_tree_field) among them.
assert.deepEqual(Object.keys(treeValues).sort(), [...TREE_FIELDS].sort(), 'TreeField');
assert.deepEqual(Object.keys(frameValues).sort(), [...FRAME_FIELDS].sort(), 'FrameField');
const protocol = await fs.readFile('apps/editor/src/protocol.ts', 'utf8');
for (const [type, values] of Object.entries({
    BoxField: Object.keys(boxValues),
    StrokePart: Object.keys(strokeValues),
    FlowField: [...flowLengths, 'columns', 'column-balance', 'size'],
    FigureField: Object.keys(figureValues),
})) {
    const union = new RegExp(`type ${type} =([^;]*);`).exec(protocol.replace(/\/\/.*/g, ''))[1];
    const fields = [...union.matchAll(/'([^']+)'/g)].map((match) => match[1]);
    assert.deepEqual([...values].sort(), fields.sort(), type);
}

// A document's problems, its warnings (from 4001) left out.
const codes = (reply) =>
    reply.problems.map((problem) => problem.code).filter((code) => code < 4000);
// The problems an edit of a kind may make: an option a frame on a path does not take (3135), a second
// column in a frame as large as its text (3176), and an object wider than the margin it is put in
// (3107).
const makes = {
    'frame as large as its text': [3176],
    'frame on a path': [3135],
    'rectangle free in text': [3107],
    'line in text': [3107],
    'group in text': [3107],
    'use in text': [3107],
};

/** The span of the first or the last call of `name` in `text`: the command, its options and its body. */
const spanOf = (text, name, first) => {
    const start = first ? text.indexOf('\\' + name) : text.lastIndexOf('\\' + name);
    let at = start + 1 + name.length;
    for (const [open, close] of ['()', '{}']) {
        if (text[at] !== open) continue;
        let depth = 0;
        do {
            depth += text[at] === open ? 1 : text[at] === close ? -1 : 0;
            at++;
        } while (depth);
    }
    return [start, at];
};

// What is already so on every kind above: an option's default, which is not written, and Fit once,
// which needs an image whose group fits it. And what the language takes on none of them: a figure's
// height without its picture's width, and text along the outline of an object in text.
const unwritten = [
    'box column-rule none',
    'box corner 0',
    'box fill none',
    'box first-baseline ascent',
    'box shape none',
    'box vertical-align top',
    'decorations 0',
    'figure height set',
    'flow unbalanced',
    'image fit none',
    'image fit once',
    'line cap butt',
    'line dash solid',
    'line end none',
    'line join miter',
    'line overprint none',
    'line position center',
    'line start none',
    'line width 1',
    'paint none',
    'text label true',
    'text route straight',
    'text wrap outline',
    'text wrap-gap 0pt',
    'text wrap-side both',
    'tree set wrap-gap 0pt',
    'tree set wrap-side both',
    'use input default',
];

const worker = new EditorWorker(path.resolve(process.argv[2]), [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
]);
try {
    const portable = await portableAssets();
    const host = await createEditorHost({
        worker,
        starter: Buffer.from(blank),
        manifest: {
            ...portable.manifest,
            workerProtocol: VERSION,
            nativeBuild: JSON.parse(await fs.readFile(process.argv[2] + '.build.json', 'utf8'))
                .configuration,
        },
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
    });
    const writer = 'object-edits-writer-aaaaaaa',
        page = 'object-edits-page-aaaaaaaaa';
    let current = await host.post('lease', { writer, page });
    const next = () => String(BigInt(current.highWater) + 1n);
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const command = async (kind, extra = {}) =>
        (current = await post('command', { kind, sequence: next(), ...extra }));
    const text = () => Buffer.from(current.source, 'base64').toString('utf8');
    const named = new Set(),
        changed = new Set();
    let sent = 0;
    for (const [kind, { make, name = kind, first = false, edits }] of Object.entries(kinds)) {
        current = await post('open', {
            sequence: next(),
            bytes: Buffer.from(
                blank +
                    '\\style(styled, fill: blue, wrap: bounds)\n' +
                    '\\style(small, font-size: 8pt)\n' +
                    '\\let(dot: \\ellipse(width: 1in, height: 1in), ' +
                    'plate: \\rectangle(width: 1in, height: 1in))\n' +
                    '\\artwork(mark, inputs: (ink: black))' +
                    '{\\rectangle(width: 1in, height: 1in, fill: ink)}\n' +
                    '\\page(sheet, width: 8in, height: 10in){\n}\n',
            ).toString('base64'),
            name: 'Blank.litryn',
        });
        for (const step of make) {
            if (first) current = await post('render', { sections: true });
            if (step.typed) {
                // Blank's own text, or the end of the page written after it.
                const at = step.into === 'text' ? text().indexOf('{') + 1 : text().lastIndexOf('}');
                await command('source', {
                    changes: [{ from: at, to: at, text: step.typed + '\n' }],
                });
            } else await command(...step);
            assert.equal(current.status, 0, `${kind} is drawn`);
        }
        const before = text();
        const graph = (await post('publishing-state')).publishing;
        assert.equal(graph.outcome, 0, `${kind}: ${before}`);
        const [start, end] = spanOf(before, name, first);
        const had = codes(await post('render', { sections: true })),
            steps = current.steps;
        for (const [what, command_, body] of edits(graph)) {
            named.add(what);
            sent++;
            // These read the published page: where the object stands, and which text it is in.
            if (command_ === 'text-object-set' || command_ === 'free-move')
                current = await post('render', { sections: true });
            // A refusal is an answer; no answer, or one the host cannot read, ended the session.
            const reply = await command(command_, body).catch((error) =>
                assert.fail(`${kind}: ${what} ended the session: ${error.message}`),
            );
            const after = text();
            const said = `${kind}: ${what}, ${JSON.stringify(after)}`;
            if (reply.status || after === before) {
                assert.equal(after, before, said);
                continue;
            }
            changed.add(what);
            // Two edits change one thing more: a frame's new name where its text names it, and an
            // object freed from lines of its own, which takes the blank line parting it from its
            // text (EDITOR_APP "Objects in text").
            let kept = before.slice(end);
            if (kind === 'frame' && what === 'tree rename')
                kept = kept.replace('through: frame1)', 'through: renamed)');
            if (what === 'text anchor free' && kept.startsWith('\n\n')) kept = kept.slice(2);
            assert.equal(after.slice(0, start), before.slice(0, start), said);
            assert.equal(after.slice(after.length - kept.length), kept, said);
            assert(after.length >= start + kept.length, said);
            assert.equal(reply.steps, steps + 1, said);
            // Written where the language reads it, it makes no problem the object did not have.
            const now = codes(await post('render', { sections: true }));
            for (const code of had) now.splice(now.indexOf(code), 1);
            assert.deepEqual(
                now.filter((code) => !makes[kind]?.includes(code)),
                [],
                said,
            );
            await command('undo');
            assert.equal(text(), before, said);
        }
    }
    // Each is an edit of some object: one that none takes says nothing of where it is written.
    assert.deepEqual(
        [...named].filter((what) => !changed.has(what) && !what.endsWith(' removed')).sort(),
        unwritten,
    );
    console.log(
        `PASS ${sent} edits of ${Object.keys(kinds).length} kinds of object stay inside it`,
    );
} finally {
    worker.close();
}
