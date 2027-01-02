import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState } from '../../state/slices';
import { graphicFacts } from './graphic_facts';

const inch = (n: string, d = '1') => ({ numerator: n, denominator: d, negative: false });
const none = { kind: 'none' };
const named = (name: string) => ({ kind: 'named', name });
const nodeBox = {
    fill: none,
    stroke: none,
    strokeForm: 'none',
    strokeWidth: null,
    corner: 'none',
    radius: null,
    radii: null,
    fromStyle: {
        fill: false,
        paint: false,
        width: false,
        edgePaint: [false, false, false, false],
        edgeWidth: [false, false, false, false],
        corners: [false, false, false, false],
    },
    edges: null,
};
// A rectangle as the session resolves one given neither a fill nor a stroke (LANGUAGE §5).
const drawn = {
    id: '',
    node: 0,
    page: 0,
    shape: 'rectangle',
    outline: '',
    lengths: [inch('1'), inch('2'), inch('3'), inch('1')],
    rgb: [0, 0, 0],
    fill: none,
    fillWritten: false,
    stroke: {
        painted: true,
        form: 'none',
        width: inch('1', '72'),
        paint: named('black'),
        rgb: [0, 0, 0],
        paintWritten: false,
        widthWritten: false,
        cap: 'butt',
        join: 'miter',
        position: 'center',
        start: 'none',
        end: 'none',
        dash: 'solid',
    },
    overprint: 'none',
    cmyk: null,
};

function factsOf(graphic: object, stroke: object = {}, label = false) {
    const state = initialState();
    const shape = { ...drawn, ...graphic, stroke: { ...drawn.stroke, ...stroke } };
    const graph = {
        outcome: 0,
        graphics: [shape],
        pages: [{ width: inch('8'), height: inch('10') }],
        nodes: [
            { box: shape.shape === 'rectangle' ? nodeBox : undefined, kind: 'graphic', end: 1 },
            ...(label ? [{ kind: 'frame', end: 2, label: true }] : []),
        ],
        frames: label ? [{ node: 1, story: 0 }] : [],
        stories: [{ style: 1 }],
        styles: [{ id: '#document' }, { id: 'small' }],
        values: [{ id: 'rust' }],
    };
    return graphicFacts({
        ...state,
        selection: { ...state.selection, subject: { kind: 'object', key: '#0' } },
        model: {
            ...state.model,
            publishing: { key: { document: state.session.document }, graph },
        },
    } as never)!;
}

test('a new shape shows no fill and its default outline, black at 1pt, as in force', () => {
    const facts = factsOf({});
    assert.deepEqual(facts.colour, { value: 'none', inForce: '' });
    assert.deepEqual(facts.stroke.paint, { value: '', inForce: 'black' });
    assert.deepEqual(facts.stroke.width, { value: '', inForce: '1' });
    assert(!facts.stroke.partsOff && !facts.stroke.paintOff, 'its parts are its to change');
    const { paint, width, inForce } = facts.box!.edges.top;
    assert.deepEqual([paint, width, inForce], ['black', '1', true], 'each edge is that line');
});

test('a fill written shows as written, with no outline left', () => {
    const facts = factsOf(
        { rgb: [180, 80, 40], fill: { kind: 'named', value: 0 }, fillWritten: true },
        { painted: false, paint: none },
    );
    assert.deepEqual(facts.colour, { value: 'rust', inForce: '' });
    assert.deepEqual(facts.stroke.paint, { value: 'none', inForce: '' });
    assert.match(facts.stroke.partsOff, /stroke first/, 'one that paints nothing has no parts');
    assert.equal(facts.box!.edges.top.paint, 'none');
});

test("a colour with no name shows as #rrggbb, and a style's paint as in force", () => {
    const written = { kind: 'written' };
    assert.deepEqual(factsOf({ rgb: [1, 2, 255], fill: written, fillWritten: true }).colour, {
        value: '#0102ff',
        inForce: '',
    });
    assert.deepEqual(factsOf({ rgb: [1, 2, 255], fill: written }).colour, {
        value: '',
        inForce: '#0102ff',
    });
    // A record giving its width alone keeps the default line's black.
    const wide = factsOf({}, { form: 'record', width: inch('2', '72'), widthWritten: true });
    assert.deepEqual(wide.stroke.width, { value: '2', inForce: '' });
    assert.deepEqual(wide.stroke.paint, { value: '', inForce: 'black' });
});

test("a line's Colour is its stroke's; an ellipse's whole stroke is its own to change", () => {
    const line = factsOf({ shape: 'line', fill: named('black') }, { paint: none });
    assert.deepEqual(line.colour, { value: '', inForce: 'black' });
    assert.deepEqual(line.stroke.paint, line.colour);
    assert.match(line.stroke.paintOff, /colour above/, 'changed in Colour');
    assert(!factsOf({ shape: 'ellipse' }).stroke.paintOff);
    const edges = factsOf({}, { form: 'edges', paintWritten: false });
    assert.match(edges.stroke.paintOff, /under Edge/, 'changed edge by edge');
});

test('a line shows what its ends are tied to, its turns and its label', () => {
    const plain = factsOf({ shape: 'line' }).way!;
    assert.deepEqual(
        [plain.from, plain.to, plain.route, plain.turnAt, plain.corner, plain.label],
        ['', '', 'straight', '', '', null],
    );
    const line = {
        from: { object: 'check', point: 'right' },
        to: { object: 'done', point: '' },
        route: 'elbow',
        routeStyled: false,
        turnAt: inch('1', '2'),
        corner: inch('0'),
        label: { at: null, share: { numerator: '1', denominator: '5' }, side: 'center' },
    };
    const way = factsOf({ shape: 'line', line }, {}, true).way!;
    assert.deepEqual([way.from, way.to, way.route], ['check.right', 'done', 'elbow']);
    assert.deepEqual([way.turnAt, way.corner], ['0.5in', '']);
    assert.deepEqual(way.label, {
        at: '20%',
        side: 'center',
        style: 'small',
        styles: [{ value: 'small', label: 'small' }],
    });
    assert.equal(factsOf({}).way, null, 'no other shape has one');
});
