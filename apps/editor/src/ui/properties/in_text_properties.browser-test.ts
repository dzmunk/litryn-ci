import { createEvents } from '../../state/events';
import { initialState, type Outcome, type TextObject } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { inTextToolbar } from '../shell/in_text_toolbar';
import type { UiContext } from '../shell/context';
import { createInTextProperties, shownPaint, writtenPaint } from './in_text_properties';
import type { KitChoice } from '../kit/dropdown';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

const rect: TextObject = {
    story: 'body',
    figure: 0,
    page: 0,
    command: 'rectangle',
    free: true,
    inLine: false,
    sized: true,
    outlined: false,
    source: [0, 60],
    options: [
        ['anchor', 'free', 12],
        ['x', '9pt', 21],
        ['width', '1in', 30],
        ['fill', 'rust', 40],
        ['stroke', '(r: 200, g: 0, b: 16)', 50],
    ],
};
// As it is drawn: no paint, its default outline in force.
const plain: TextObject = { ...rect, figure: 2, outlined: true, options: [] };
// A visual command's call in its line, which takes no option of its own but where it stands.
const call: TextObject = {
    ...rect,
    figure: 1,
    command: 'beacon',
    free: false,
    inLine: true,
    sized: false,
    options: [],
};

const figure: TextObject = {
    ...rect,
    figure: 6,
    command: 'figure',
    free: false,
    options: [],
    figureFields: { ordinal: 2, align: 'end', width: '2in', alt: '"The river"' },
};

// A line standing free: it runs to its end, and has no width or height of its own.
const line: TextObject = {
    ...rect,
    figure: 3,
    command: 'line',
    options: [
        ['anchor', 'free', 6],
        ['x', '72pt', 15],
        ['y', '9pt', 24],
        ['to', '(x: 144pt, y: 36pt)', 33],
    ],
};

function setup(answer: Outcome) {
    const { store, writers } = createStore(initialState());
    const ran: unknown[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown) => {
                ran.push([id, arg]);
                await settle();
                return answer;
            },
        },
    } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '4' });
    writers.publication.set({ id: 'p' });
    const key = { document: '1', revision: '4', publication: 'p' };
    const values = [{ id: 'rust', spelled: '(r: 180, g: 80, b: 40)' }];
    writers.model.set({
        publishing: { key, graph: { values, pages: [{ id: '@page1' }] } as never },
        textObjects: { key, objects: [rect, call, plain, figure, line] },
    });
    const select = (o: TextObject) =>
        writers.selection.set({
            subject: {
                kind: 'in-text',
                key: `${o.story} ${o.figure}`,
                what: o.command,
                page: 1,
                publication: 'p',
            },
        });
    return { ui, ran, select, writers };
}

const field = (root: HTMLElement, test: string) =>
    root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
const control = (root: HTMLElement, test: string) =>
    field(root, test).querySelector<HTMLInputElement | KitChoice>('input, .kit-dropdown__trigger')!;

test('the toolbar reads a held drag on mount without Properties and restores a refused size', async (root) => {
    const { ui, select, ran } = setup({ kind: 'refused', reason: 'Width is positive.' });
    select(rect);
    const preview = {
        key: 'body 0',
        document: '1',
        revision: '4',
        delta: { x: 0.125, y: 0, width: 0.25, height: 0 },
    };
    const stop = ui.events.on('free-preview-ready', () => ui.events.emit('free-preview', preview));
    const bar = inTextToolbar(ui);
    root.append(bar.root);
    const width = control(bar.root, 'selection.width');
    assert.equal(width.value, '90pt', 'a held resize');
    assert.equal(control(bar.root, 'selection.x').value, '18pt', 'preview of the new left edge');
    assert.equal(ran.length, 0, 'no commands during preview');
    ui.events.emit('free-preview', { ...preview, delta: null });
    assert.equal(width.value, '1in', 'original units');
    width.value = '-2pt';
    width.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(width.value, '1in', 'refusal restores the current option');
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.set-in-text', { document: '1', key: 'body 0', name: 'width', value: '-2pt' }],
        ]),
        'one command',
    );
    select(call);
    await settle();
    assert.ok(bar.root.hidden, 'no dimensions for an inline visual call');
    select(figure);
    await settle();
    assert.ok(!bar.root.hidden && field(bar.root, 'selection.x').hidden, 'a figure has size only');
    assert.equal(width.value, '2in', 'the new selection');
    stop();
    bar.destroy();
});

test('a free drag previews signed offsets without editing and holds its panel across a read', async (root) => {
    const { ui, ran, select, writers } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    select(rect);
    await settle();
    const pos = (name: string) => control(properties.root, 'in-text.' + name).value;
    const event = {
        key: 'body 0',
        document: '1',
        revision: '4',
        delta: { x: -0.25, y: 0.125, width: 0.5, height: 0 },
    };
    ui.events.emit('free-preview', { ...event, revision: '3' });
    assert.equal(pos('x'), '9pt', 'another revision is ignored');
    ui.events.emit('free-preview', event);
    assert.equal(pos('x'), '-9pt', 'negative offset');
    assert.equal(pos('y'), '9pt', 'unwritten offset starts at zero');
    assert.equal(pos('width'), '108pt', 'width from inches');
    ui.events.emit('free-preview', { ...event, delta: null });
    assert.equal(pos('x'), '9pt', 'the original spelling');
    assert.equal(pos('y'), '', 'still unwritten');
    assert.equal(pos('width'), '1in', 'the original unit');
    ui.events.emit('free-preview', event);
    writers.session.set({ revision: '5' });
    await settle();
    assert.ok(properties.root.inert && !properties.root.hidden, 'same panel while waiting');
    assert.equal(pos('x'), '-9pt', 'the value holds');
    writers.model.set({
        textObjects: { key: { document: '1', revision: '5', publication: 'p' }, objects: [rect] },
    });
    await settle();
    assert.ok(!properties.root.inert, 'ready again');
    assert.equal(pos('x'), '9pt', 'the new reading is authoritative');
    assert.equal(ran.length, 0, 'no option commands');
    properties.destroy();
});

test('a free shape shows its options as written, and a field writes its one option', async (root) => {
    const { ui, ran, select } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    assert.ok(properties.root.hidden, 'no object in text selected');
    select(rect);
    await settle();
    assert.ok(!properties.root.hidden, 'shown');
    assert.equal(control(properties.root, 'in-text.anchor').value, 'free', 'free');
    assert.equal(control(properties.root, 'in-text.x').value, '9pt', 'as written');
    assert.equal(control(properties.root, 'in-text.y').value, '', 'unwritten');
    assert.equal(control(properties.root, 'in-text.width').value, '1in', 'its width');
    assert.equal(field(properties.root, 'in-text.fill').dataset.kind, 'fill', 'a fill well');
    assert.ok(!field(properties.root, 'in-text.paint').hidden, 'a shape has paints');
    const x = control(properties.root, 'in-text.x') as HTMLInputElement;
    x.value = '18pt';
    x.dispatchEvent(new Event('change'));
    const anchor = control(properties.root, 'in-text.anchor');
    anchor.value = 'above';
    anchor.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.set-in-text', { document: '1', key: 'body 0', name: 'x', value: '18pt' }],
            [
                'object.set-in-text',
                { document: '1', key: 'body 0', name: 'anchor', value: 'above' },
            ],
        ]),
        'one command per field, in order',
    );
    properties.destroy();
});

test("a shape's default outline shows muted in Stroke, and None takes it away", async (root) => {
    const { ui, ran, select } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    select(plain);
    await settle();
    const fill = field(properties.root, 'in-text.fill');
    const stroke = field(properties.root, 'in-text.stroke');
    assert.ok(fill.hasAttribute('data-none'), 'no fill');
    assert.ok(stroke.hasAttribute('data-in-force'), 'the outline is in force, not written');
    const well = stroke.querySelector('button')!;
    assert.equal(well.getAttribute('aria-label'), 'Stroke: black', 'and is named');
    well.click();
    stroke.querySelector<HTMLButtonElement>('.kit-colour-well__swatch[data-none]')!.click();
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.set-in-text', { document: '1', key: 'body 2', name: 'stroke', value: 'none' }],
        ]),
        'None is written',
    );
    properties.destroy();
});

test('an object in its line shows only what applies to it', async (root) => {
    const { ui, select } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    select(call);
    await settle();
    assert.equal(control(properties.root, 'in-text.anchor').value, 'inline', 'unwritten: inline');
    assert.ok(field(properties.root, 'in-text.x').hidden, 'no place in a line');
    assert.ok(field(properties.root, 'in-text.size').hidden, "its artwork's size, not its own");
    assert.ok(field(properties.root, 'in-text.paint').hidden, 'a call has no paints');
    assert.ok(field(properties.root, 'in-text.wrap-section').hidden, 'no wrap in a line');
    properties.destroy();
});

test('a line shows its place, never a width or height', async (root) => {
    const { ui, select } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    const bar = inTextToolbar(ui);
    root.append(properties.root, bar.root);
    select(line);
    await settle();
    assert.equal(control(properties.root, 'in-text.x').value, '72pt', 'its place');
    assert.ok(field(properties.root, 'in-text.size').hidden, 'no size section');
    assert.ok(!bar.root.hidden, 'the toolbar shows its place');
    assert.equal(control(bar.root, 'selection.x').value, '72pt', 'its place in the toolbar');
    for (const axis of ['width', 'height'])
        assert.ok(field(bar.root, `selection.${axis}`).hidden, `no ${axis} in the toolbar`);
    properties.destroy();
    bar.destroy();
});

test('a refusal shows under the field that was refused', async (root) => {
    const { ui, select } = setup({ kind: 'refused', reason: 'A width is positive.' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    select(rect);
    await settle();
    const width = control(properties.root, 'in-text.width') as HTMLInputElement;
    width.value = '0in';
    width.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    const error = field(properties.root, 'in-text.error');
    assert.equal(error.textContent, 'A width is positive.', 'the reason');
    assert.equal(width.getAttribute('aria-invalid'), 'true', 'the field marked');
    properties.destroy();
});

test('a paint is written by name, as an sRGB record, or none', () => {
    assert.equal(writtenPaint('rust'), 'rust', 'a name');
    assert.equal(writtenPaint('#c80010'), '(r: 200, g: 0, b: 16)', 'a hex');
    assert.equal(writtenPaint(null), 'none', 'None');
    assert.equal(shownPaint('(r: 200, g: 0, b: 16)'), '#c80010', 'a record');
    assert.equal(shownPaint('none'), null, 'none written');
    assert.equal(shownPaint(undefined), null, 'unwritten');
});

test('a figure shows its own placement and its picture fields in Properties', async (root) => {
    const { ui, ran, select } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    select(figure);
    await settle();
    assert.equal(control(root, 'in-text.anchor').value, 'above', 'default anchor');
    assert.equal(control(root, 'in-text.align').value, 'end', 'written alignment');
    assert.equal(control(root, 'in-text.span').value, '', 'default column');
    assert.equal(control(root, 'in-text.width').value, '2in', 'picture width');
    const alt = control(root, 'in-text.alt');
    assert.equal(alt.value, 'The river', 'decoded alternative text');
    assert.ok(field(root, 'in-text.paint').hidden, 'no shape paint');
    assert.ok(field(root, 'in-text.wrap-section').hidden, 'no figure wrap');
    alt.value = 'Estuary';
    alt.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.set-in-text', { document: '1', key: 'body 6', name: 'alt', value: 'Estuary' }],
        ]),
        'the story index identifies the selected object',
    );
    select(rect);
    await settle();
    assert.ok(field(root, 'in-text.alt').hidden, 'figure fields close on a shape');
    assert.equal(control(root, 'in-text.anchor').value, 'free', 'the shape can still be free');
    properties.destroy();
});
