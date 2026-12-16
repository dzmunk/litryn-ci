// Properties for a selected drawn shape (LANGUAGE §5): Position and size, Colour, Stroke, Corners
// and edges (a rectangle's box), Print colour and Text wrap. Each field is written on that shape
// as one checked edit and one Undo step (`object.set`), a refusal shown under the sections. A
// path or a declared outline keeps its declaration's size; a line has a stroke only.
import { make } from '../kit/dom';
import { textField } from '../kit/field';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { committer, pairRow, refusal } from './field_commit';
import {
    type Build,
    length,
    option,
    paint,
    points,
    showBound,
    type Spec,
    titled,
} from './field_rows';
import { type GraphicFacts, graphicFacts, sameGraphic } from './graphic_facts';
import { cornerRows, edgeRows } from './object_rows';
import { swatchesOf } from './swatches';

type Rows = Build<GraphicFacts>;
const HEADS = titled(['none', 'arrow', 'triangle', 'circle', 'bar']);
const DASH: Choice[] = [
    ...titled(['solid', 'dashed', 'dotted']),
    { value: 'custom', label: 'Custom', disabled: true },
];
const WRAP: Choice[] = [
    { value: 'none', label: 'None' },
    { value: 'outline', label: 'Around its outline' },
    { value: 'bounds', label: 'Around its box' },
    { value: 'jump', label: 'Jump over it' },
    { value: 'jump-column', label: 'Jump to next column' },
];
const SIDE: Choice[] = [
    { value: 'largest', label: 'Largest side' },
    { value: 'both', label: 'Both sides' },
    ...titled(['left', 'right', 'inside', 'outside']),
];

/** X and Y, width and height, two to a row. */
function positionRows(b: Rows) {
    const at = (name: 'x' | 'y' | 'width' | 'height', spec: Spec) =>
        length(b, name, spec, (f) => ({ value: f.lengths[name], off: !f.sized }));
    return [
        pairRow(
            at('x', { label: 'X', test: 'graphic.x', lead: 'X' }),
            at('y', { label: 'Y', test: 'graphic.y', lead: 'Y' }),
        ),
        pairRow(
            at('width', { label: 'Width', test: 'graphic.width', lead: 'W' }),
            at('height', { label: 'Height', test: 'graphic.height', lead: 'H' }),
        ),
    ];
}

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
                { value: 'fill', label: 'Fill', disabled: f.line },
                { value: 'stroke', label: 'Stroke' },
                { value: 'both', label: 'Both', disabled: f.line },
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
        taken = (_: GraphicFacts) => true,
    ) =>
        option(b, name, spec, choices, (f) => ({
            value: f.stroke[name],
            off: !f.stroke.open || !taken(f),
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
            (f) => ({ ...f.stroke.width, fromStyle: f.box?.fromStyle.width, off: !f.stroke.open }),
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
            (f) => f.stroke.positioned,
        ),
        part(
            'start',
            { label: 'Start', test: 'graphic.line-start' },
            HEADS,
            (f) => f.stroke.headed,
        ),
        part('end', { label: 'End', test: 'graphic.line-end' }, HEADS, (f) => f.stroke.headed),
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

/** How text wraps it: the wrap, its gap and its side. */
function wrapRows(b: Rows) {
    return [
        option(
            b,
            'wrap',
            { label: 'Wrap', test: 'graphic.wrap' },
            (f) => WRAP.map((w) => ({ ...w, disabled: w.value === 'outline' && f.line })),
            (f) => ({ value: f.wrap }),
        ),
        points(
            b,
            { label: 'Gap', test: 'graphic.wrap-gap' },
            (f) => ({ value: f.wrapGap, title: f.wrapGapEdges ? 'Written by edge in Source' : '' }),
            (value, field) => b.write('wrap-gap', field, value),
        ),
        option(b, 'wrap-side', { label: 'Side', test: 'graphic.wrap-side' }, SIDE, (f) => ({
            value: f.wrapSide,
            off: f.wrap !== 'bounds' && f.wrap !== 'outline',
        })),
    ];
}

/** Its sections in order; returns the box's, which shows only for a shape with a box. */
function sections(b: Rows, root: HTMLElement) {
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
    for (const [title, rows] of [
        ['Position and size', positionRows(b)],
        ['Colour', colourRows(b)],
        ['Stroke', strokeRows(b)],
    ] as const) {
        const section = panelSection({ title, test: 'properties.graphic' });
        section.body.append(...rows);
        root.append(section);
    }
    root.append(boxed);
    for (const [title, rows] of [
        ['Print colour', printRows(b)],
        ['Text wrap', wrapRows(b)],
    ] as const) {
        const section = panelSection({ title, test: 'properties.graphic', expanded: false });
        section.body.append(...rows);
        root.append(section);
    }
    return boxed;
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
    const boxed = sections(b, root);
    root.append(line);
    const show = (next: GraphicFacts) => {
        const swatches = swatchesOf(ui.store.get());
        for (const field of b.paints) field.setSwatches(swatches);
        for (const bound of b.bound) showBound(bound, next);
        boxed.hidden = !next.box;
    };
    const destroy = ui.store.watch(
        graphicFacts,
        (next) => {
            facts = next;
            root.hidden = !next;
            root.dataset.testKey = next?.key ?? '';
            if (next) show(next);
        },
        sameGraphic,
    );
    return { root, destroy };
}
