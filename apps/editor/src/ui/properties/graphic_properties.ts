// Properties for a selected drawn shape (LANGUAGE §5): Position and size, Colour, Stroke, Corners
// and edges (a rectangle's box) and Print colour. Each field is written on that shape as one
// checked edit and one Undo step (`object.set`), a refusal shown under the sections. A path or a
// declared outline keeps its declaration's size; a line has a stroke only.
import { say } from '../../messages/say';
import { positionRows, watchPosition } from './page_geometry';
import { make } from '../kit/dom';
import { textField } from '../kit/field';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { committer, refusal } from './field_commit';
import { type Build, option, paint, points, showBound, type Spec, titled } from './field_rows';
import { type GraphicFacts, graphicFacts, sameGraphic } from './graphic_facts';
import { watchObject } from './object_reading';
import { type LineFacts, lineRows } from './line_rows';
import { cornerRows, edgeRows } from './object_rows';
import { swatchesOf } from './swatches';

const POSITION = {
    x: { test: 'graphic.x' },
    y: { test: 'graphic.y' },
    width: { test: 'graphic.width' },
    height: { test: 'graphic.height' },
};

type Rows = Build<GraphicFacts>;
const NO_WAY: LineFacts = {
    from: '',
    to: '',
    objects: null,
    route: 'straight',
    turnAt: '',
    corner: '',
    label: null,
};
const HEADS = titled(['none', 'arrow', 'triangle', 'circle', 'bar']);
const DASH: Choice[] = [
    ...titled(['solid', 'dashed', 'dotted']),
    { value: 'custom', label: 'Custom', disabled: say('properties.set-in-source') },
];
const unfilled = (f: GraphicFacts) => (f.line ? say('properties.line-fill') : '');
/** Its colour, and which of its paints overprint. */
function colourRows(b: Rows) {
    return [
        // A line is its stroke: its colour is never None.
        paint(b, 'fill', { label: 'Colour', test: 'graphic.fill' }, (f) => ({
            ...f.colour,
            fromStyle: f.box?.fromStyle.fill,
            none: !f.line,
        })),
        option(
            b,
            'overprint',
            { label: 'Overprint', test: 'graphic.overprint' },
            (f) => [
                { value: 'none', label: 'None' },
                { value: 'fill', label: 'Fill', disabled: unfilled(f) },
                { value: 'stroke', label: 'Stroke' },
                { value: 'both', label: 'Both', disabled: unfilled(f) },
            ],
            (f) => ({ value: f.overprint }),
        ),
    ];
}

/** Its stroke: a box's paint by name, then its own record's parts. */
function strokeRows(b: Rows) {
    const part = (
        name: 'dash' | 'cap' | 'join' | 'position' | 'start' | 'end',
        spec: Spec,
        choices: Choice[],
        off = (_: GraphicFacts) => '',
    ) =>
        option(b, name, spec, choices, (f) => ({
            value: f.stroke[name],
            off: off(f) || f.stroke.partsOff,
        }));
    return [
        paint(b, 'stroke', { label: 'Stroke', test: 'graphic.stroke-paint' }, (f) => ({
            ...f.stroke.paint,
            fromStyle: f.box?.fromStyle.paint,
            off: f.stroke.paintOff,
        })),
        points(
            b,
            { label: 'Width', test: 'graphic.line-width' },
            (f) => ({
                ...f.stroke.width,
                fromStyle: f.box?.fromStyle.width,
                off: f.stroke.partsOff,
            }),
            (value, field) => b.write('stroke-width', field, value),
        ),
        part('dash', { label: 'Dash', test: 'graphic.line-dash' }, DASH),
        part(
            'cap',
            { label: 'Cap', test: 'graphic.line-cap' },
            titled(['butt', 'round', 'square']),
        ),
        part(
            'join',
            { label: 'Join', test: 'graphic.line-join' },
            titled(['miter', 'round', 'bevel']),
        ),
        part(
            'position',
            { label: 'Position', test: 'graphic.line-position' },
            titled(['center', 'inside', 'outside']),
            (f) => f.stroke.positionOff,
        ),
        part(
            'start',
            { label: 'Start', test: 'graphic.line-start' },
            HEADS,
            (f) => f.stroke.headsOff,
        ),
        part('end', { label: 'End', test: 'graphic.line-end' }, HEADS, (f) => f.stroke.headsOff),
    ];
}

/** Its CMYK ink's shares, `80 10 0 20`, each a percent with up to two decimals. */
function printRows(b: Rows) {
    const cmyk = textField({
        label: 'CMYK',
        placeholder: 'c m y k',
        test: 'graphic.cmyk',
        onCommit: (value) => b.write('cmyk', cmyk, value),
    });
    b.bound.push({ field: cmyk, show: (f) => ({ value: f.cmyk }) });
    return [cmyk.element];
}

/** Its sections in order; `show` hides those its shape does not have. */
function sections(b: Rows, root: HTMLElement, addLabel: () => void) {
    const boxed = panelSection({ title: 'Corners and edges', test: 'properties.graphic-box' });
    boxed.body.append(
        ...cornerRows(b, {
            which: { label: 'Corners', test: 'graphic.corner-which' },
            radius: { label: 'Radius', test: 'graphic.corner' },
        }),
        ...edgeRows(b, {
            edge: { label: 'Edge', test: 'graphic.edge' },
            paint: { label: 'Edge stroke', test: 'graphic.edge-paint' },
            width: { label: 'Edge width', test: 'graphic.edge-width' },
        }),
    );
    const way = lineRows(b, (f: GraphicFacts) => f.way ?? NO_WAY, addLabel);
    const line = panelSection({ title: 'Line', test: 'properties.graphic-line' });
    line.body.append(...way.elements);
    for (const [title, rows] of [
        ['Position and size', positionRows(b, POSITION)],
        ['Colour', colourRows(b)],
        ['Stroke', strokeRows(b)],
    ] as const) {
        const section = panelSection({ title, test: 'properties.graphic' });
        section.body.append(...rows);
        root.append(section);
    }
    const print = panelSection({
        title: 'Print colour',
        test: 'properties.graphic',
        expanded: false,
    });
    print.body.append(...printRows(b));
    root.append(line, boxed, print);
    return {
        // A line's way is a line's, corners and edges a rectangle's (LANGUAGE §5 `corner`, a
        // stroke by edge).
        show(facts: GraphicFacts) {
            line.hidden = !facts.way;
            if (facts.way) way.show(facts.way);
            boxed.hidden = !facts.box || facts.shape !== 'rectangle';
        },
    };
}

export function createGraphicProperties(ui: UiContext) {
    const root = make('div', 'properties');
    root.dataset.test = 'properties.graphic';
    const commit = committer(ui);
    let facts: GraphicFacts | null = null;
    const line = make('p');
    line.dataset.test = 'graphic.error';
    const error = refusal(line);
    const b: Rows = {
        bound: [],
        paints: [],
        corner: 'all',
        edge: 'top',
        write(field, marked, value, part = {}) {
            if (!facts) return;
            const { key, document } = facts;
            commit(marked, 'object.set', { key, document, field, value, ...part }, error);
        },
        redraw: () => facts && show(facts),
    };
    const parts = sections(b, root, () => facts && ui.events.emit('label-line', facts.key));
    root.append(line);
    const show = (next: GraphicFacts) => {
        const swatches = swatchesOf(ui.store.get());
        for (const field of b.paints) field.setSwatches(swatches);
        for (const bound of b.bound) showBound(bound, next);
        parts.show(next);
    };
    const destroy = watchObject(
        ui,
        graphicFacts,
        (next) => {
            facts = next;
            root.hidden = !next;
            root.dataset.testKey = next?.key ?? '';
            if (next) show(next);
        },
        sameGraphic,
    );
    return { root, destroy: watchPosition(ui, b, () => facts, destroy) };
}
