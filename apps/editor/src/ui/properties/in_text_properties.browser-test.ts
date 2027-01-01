import type { TextObject } from '../../state/slices';
import { assert, test } from '../../testing/browser_harness';
import {
    call,
    control,
    drawn,
    field,
    figure,
    line,
    sent,
    turned,
    plain,
    rect,
    settle,
    setup,
} from '../../testing/in_text_fixture';
import { inTextToolbar } from '../shell/in_text_toolbar';
import { whyAt } from '../kit/barred';
import { createInTextProperties, writtenPaint } from './in_text_properties';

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
    assert.equal(width.value, '1.25in', 'a held resize');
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
    assert.ok(field(bar.root, 'selection.width').hidden, 'no size of an inline visual call');
    const [none, ...wraps] = field(bar.root, 'selection.wrap').querySelectorAll('button');
    assert.ok(
        wraps.every((b) => b.disabled) && whyAt(none!).includes('Anchor'),
        'no wrap in its line, and where to go for one',
    );
    select(figure);
    await settle();
    assert.ok(field(bar.root, 'selection.x').hidden, 'a figure has size only');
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
    assert.equal(pos('width'), '1.5in', 'each in its own unit');
    ui.events.emit('free-preview', { ...event, delta: null });
    assert.equal(pos('x'), '9pt', 'the original spelling');
    assert.equal(pos('y'), '', 'still unwritten');
    assert.equal(pos('width'), '1in', 'the original unit');
    ui.events.emit('free-preview', event);
    writers.session.set({ revision: '5' });
    await settle();
    assert.ok(!properties.root.inert && !properties.root.hidden, 'the same panel, in use');
    assert.equal(pos('x'), '-9pt', 'the value holds');
    writers.model.set({
        textObjects: { key: { document: '1', revision: '5', publication: 'p' }, objects: [rect] },
    });
    await settle();
    assert.ok(!properties.root.hidden, 'still shown');
    assert.equal(pos('x'), '9pt', 'the new reading is authoritative');
    assert.equal(ran.length, 0, 'no option commands');
    properties.destroy();
});

test('a field typed in keeps its text, selection and keyboard while its object is read anew', async (root) => {
    const { ui, ran, select, writers } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    const bar = inTextToolbar(ui);
    root.append(properties.root, bar.root);
    select(rect);
    await settle();
    const x = control(bar.root, 'selection.x') as HTMLInputElement;
    const typed = () =>
        JSON.stringify([document.activeElement === x, x.value, x.selectionStart, x.selectionEnd]);
    const kept = JSON.stringify([true, '27pt', 1, 2]);
    x.focus();
    x.value = '27pt';
    x.setSelectionRange(1, 2);
    // A new publication of the revision: its objects are read again.
    writers.publication.set({ id: 'q' });
    await drawn();
    assert.equal(typed(), kept, 'what is typed, its selection and the keys');
    assert.ok(!bar.root.inert && !properties.root.inert, 'the bar and the panel stand, in use');
    assert.ok(!bar.root.hidden && !properties.root.hidden, 'shown');
    // A write made meanwhile names its object and document, for the session to check.
    const width = control(bar.root, 'selection.width') as HTMLInputElement;
    width.value = '2in';
    width.dispatchEvent(new Event('change'));
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([
            ['object.set-in-text', { document: '1', key: 'body 0', name: 'width', value: '2in' }],
        ]),
        'sent, not held back by the bar',
    );
    // Read, the object's place written anew elsewhere: a field typed in keeps its text, the
    // others take the values read.
    const moved: TextObject = {
        ...rect,
        options: [
            ['anchor', 'free', 12],
            ['x', '12pt', 21],
            ['width', '2in', 30],
        ],
    };
    const read = { document: '1', revision: '4', publication: 'q' };
    writers.model.set({ textObjects: { key: read, objects: [moved] } });
    await drawn();
    assert.equal(typed(), kept, 'kept through the reading');
    assert.equal(control(properties.root, 'in-text.x').value, '12pt', 'the panel takes it');
    assert.equal(width.value, '2in', 'as does the field written');
    // Gone from the next reading, the object's parts close then, not before.
    writers.session.set({ revision: '5' });
    await drawn();
    assert.ok(!bar.root.hidden && !properties.root.hidden, 'they stand while it is read');
    writers.model.set({ textObjects: { key: { ...read, revision: '5' }, objects: [] } });
    await drawn();
    assert.ok(bar.root.hidden && properties.root.hidden, 'and close once it is gone');
    properties.destroy();
    bar.destroy();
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
    assert.equal(
        ['in-text.fill', 'in-text.stroke']
            .map((test) => field(properties.root, test).querySelector('label')!.textContent)
            .join(),
        'Fill,Stroke',
        'its paints are named',
    );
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
    const wellOf = (test: string) =>
        field(properties.root, test).querySelector<HTMLElement>('.kit-colour-well')!;
    const stroke = wellOf('in-text.stroke');
    assert.ok(wellOf('in-text.fill').hasAttribute('data-none'), 'no fill');
    assert.ok(stroke.hasAttribute('data-in-force'), 'the outline is in force, not written');
    const text = control(properties.root, 'in-text.stroke') as HTMLInputElement;
    assert.equal(`${text.value}|${text.placeholder}`, '|black', 'and named, muted');
    stroke.querySelector('button')!.click();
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

test('a line shows how it goes: its turns with right angles, its label when it has one', async (root) => {
    const { ui, ran, select } = setup({ kind: 'ok' });
    const properties = createInTextProperties(ui);
    root.append(properties.root);
    const shown = () =>
        ['from', 'to', 'route', 'turn-at', 'corner', 'label-at', 'label-side', 'label-style']
            .filter((name) => !field(properties.root, `line.${name}`).hidden)
            .join(' ');
    select(line);
    await settle();
    assert.equal(shown(), 'route', 'a straight line');
    assert.equal(control(properties.root, 'line.route').value, 'straight', 'unwritten');
    select(turned);
    await settle();
    const all = 'route turn-at corner label-at label-side label-style';
    assert.equal(shown(), all, 'one with turns and a label');
    assert.equal(control(properties.root, 'line.route').value, 'elbow', 'its route');
    assert.equal(control(properties.root, 'line.label-at').value, '20%', 'its label');
    const corner = control(properties.root, 'line.corner') as HTMLInputElement;
    corner.value = '2mm';
    corner.dispatchEvent(new Event('change'));
    await settle();
    await settle();
    assert.equal(sent(ran).join(), 'body 4 corner: 2mm', 'what its corner writes');
    select(rect);
    await settle();
    assert.ok(field(properties.root, 'in-text.line').hidden, 'not for a shape');
    properties.destroy();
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
    assert.equal(writtenPaint('none'), 'none', 'None');
});
