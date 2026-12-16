import { createEvents } from '../../state/events';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import type { UiContext } from '../shell/context';
import { objectPreviews } from '../canvas/placement_preview';
import { assert, test } from '../../testing/browser_harness';
import { type Build, showBound } from './field_rows';
import { columnFields, textInsetFields } from './frame_fields';
import { type FrameFacts } from './object_facts';
import { type LengthFields, type Placement, positionFields, watchPosition } from './page_geometry';
import { edgeRows, paintRows } from './object_rows';

test('a box shows the parts its style supplies and writes None and an empty field separately', (root) => {
    const changes: string[] = [];
    const b: Build<FrameFacts> = {
        bound: [],
        paints: [],
        corner: 'top-left',
        edge: 'right',
        redraw: () => show(),
        write: (name, _field, value) => changes.push(name + '=' + value),
    };
    const fromStyle = {
        fill: true,
        paint: false,
        width: false,
        corners: [true, false, true, true],
        edgePaint: [false, true, false, false],
        edgeWidth: [false, false, false, false],
    };
    const facts = {
        box: {
            fromStyle,
            fill: 'rust',
            stroke: 'black',
            strokeWidth: '2',
            corners: ['1', '0', '1', '1'],
            edges: { right: { paint: 'white', width: '1' } },
        },
    } as unknown as FrameFacts;
    root.append(...paintRows(b).rows, ...edgeRows(b));
    const show = () => b.bound.forEach((row) => showBound(row, facts));
    show();
    const [fill, , width, , corner, , edge] = b.bound.map((row) => row.field.control);
    const marked = (control: HTMLElement) => control.hasAttribute('data-from-style');
    assert.ok(marked(fill!) && !marked(width!), 'the style gives the fill alone');
    assert.ok(marked(corner!) && marked(edge!), 'the chosen corner and edge come from the style');
    b.corner = 'all';
    fromStyle.fill = false;
    show();
    assert.ok(!marked(corner!) && !marked(fill!), 'one own corner and the own fill');
    for (const value of ['none', '']) {
        fill!.value = value;
        fill!.dispatchEvent(new Event('change'));
    }
    assert.equal(changes.join(','), 'fill=none,fill=', 'write none, then remove the fill');
});

test('the frame toolbar writes each text setting and keeps alignment off on a path', (root) => {
    const changes: string[] = [];
    const b: LengthFields<FrameFacts> = {
        bound: [],
        write: (name, _field, value) => changes.push(name + '=' + value),
    };
    root.append(
        ...columnFields(b, { test: 'placement.columns' }, { test: 'placement.gutter' }),
        ...textInsetFields(b, { test: 'placement.inset' }, { test: 'placement.vertical-align' }),
    );
    const show = (along: boolean) => {
        const facts = {
            columns: '2',
            verticalAlign: 'top',
            along,
            lengths: { gutter: '6pt', inset: '3pt' },
        } as FrameFacts;
        for (const item of b.bound) showBound(item, facts);
    };
    show(false);
    const controls = b.bound.map((entry) => entry.field.control);
    assert.equal(
        controls.map((input) => input.value).join(','),
        '2,6pt,3pt,top',
        'current frame settings',
    );
    for (const [k, value] of ['3', '1in', '2mm', 'center'].entries()) {
        controls[k]!.value = value;
        controls[k]!.dispatchEvent(new Event('change'));
    }
    assert.equal(
        changes.join(','),
        'columns=3,gutter=1in,inset=2mm,vertical-align=center',
        'one write per setting',
    );
    show(true);
    assert.ok(controls[3]!.disabled, 'no vertical alignment on a path');
    show(false);
    assert.ok(!controls[3]!.disabled, 'back on a frame');
});

test('page dimensions keep the same unavailable axes when the selected object changes', (root) => {
    const changes: string[] = [];
    const b: LengthFields<Placement> = {
        bound: [],
        write: (name, _field, value) => changes.push(name + '=' + value),
    };
    root.append(
        ...positionFields(b, {
            x: { test: 'placement.x' },
            y: { test: 'placement.y' },
            width: { test: 'placement.width' },
            height: { test: 'placement.height' },
        }),
    );
    const lengths = { x: '1in', y: '2in', width: '3in', height: '4in' };
    const check = (facts: Partial<Placement>, disabled: string) => {
        for (const item of b.bound) showBound(item, { ...facts, lengths } as Placement);
        assert.equal(
            b.bound
                .filter((entry) => entry.field.control.disabled)
                .map((entry) => entry.field.control.value)
                .join(','),
            disabled,
            'unavailable dimensions',
        );
    };
    check({ kind: 'frame', grow: 'up' }, '2in,4in');
    check({ kind: 'frame', grow: 'down' }, '4in');
    check({ kind: 'frame', shaped: true }, '3in,4in');
    check({ kind: 'graphic', sized: false }, '1in,2in,3in,4in');
    check({ kind: 'graphic', sized: true }, '');
    check({ kind: 'image' }, '');
    const field = b.bound[2]!.field.control;
    field.value = '2.5in';
    field.dispatchEvent(new Event('change'));
    assert.equal(changes.join(','), 'width=2.5in', 'only the typed field commits');
});

test('a late placement reading follows only its object and publication and never writes', (root) => {
    const { store, writers } = createStore(initialState());
    writers.session.set({ document: '1', revision: '4' });
    writers.publication.set({ id: 'p' });
    const ui = { store, events: createEvents() } as UiContext;
    const { previewPlacement } = objectPreviews(ui.events);
    const changes: string[] = [];
    const b: LengthFields<Placement> = {
        bound: [],
        write: (name) => changes.push(name),
    };
    root.append(
        ...positionFields(b, {
            x: { test: 'placement.x' },
            y: { test: 'placement.y' },
            width: { test: 'placement.width' },
            height: { test: 'placement.height' },
        }),
    );
    const facts = {
        kind: 'frame',
        key: 'lead',
        document: '1',
        grow: 'up',
        lengths: { x: '1in', y: '2in', width: '3in', height: '4in' },
    } as Placement;
    const event = { key: facts.key, publication: '1:4:p', lengths: { x: '-0.25in', y: '1.25in' } };
    previewPlacement(event);
    for (const entry of b.bound) showBound(entry, facts);
    const destroy = watchPosition(
        ui,
        b,
        () => facts,
        () => {},
    );
    const x = b.bound[0]!.field.control;
    assert.equal(x.value, '-0.25in', 'display a held drag on mount');
    assert.equal(b.bound[1]!.field.control.value, '2in', 'keep a growing frame’s locked y');
    previewPlacement({ ...event, lengths: null });
    assert.equal(x.value, '1in', 'Escape restores the reading');
    previewPlacement({ ...event, key: 'other' });
    previewPlacement({ ...event, publication: '1:3:p' });
    previewPlacement({ ...event, publication: '1:4:q' });
    previewPlacement({ ...event, publication: '2:4:p' });
    assert.equal(x.value, '1in', 'other objects, documents, revisions and publications');
    destroy();
    previewPlacement(event);
    assert.equal(x.value, '1in', 'no late preview after unmount');
    assert.equal(changes.length, 0, 'a preview sends no edit');
});
