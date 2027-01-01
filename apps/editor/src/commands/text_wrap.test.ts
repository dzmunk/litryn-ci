import { test } from 'node:test';
import assert from 'node:assert/strict';
import { say } from '../messages/say';
import { initialState, type EditorState, type Subject, type TextObject } from '../state/slices';
import type { CommandContext } from './registry';
import { textWrap, textWrapSpecs, wrapChange, wrapReading } from './text_wrap';

const at = { document: '1', revision: '4', publication: 'p' };
const values = { wrap: 'bounds', wrapSide: 'left', wrapGap: '3mm', wrapOutline: true };
/** A page of each kind of object, a decoration and a frame, then a shape in an artwork. */
const graph = {
    outcome: 0,
    pages: [{ id: 'one', side: null }],
    owners: [
        { kind: 'page', id: 'one' },
        { kind: 'artwork', id: 'leaf' },
    ],
    frames: [{ id: 'lead', node: 4, generated: false }],
    images: [{ id: '', node: 1 }],
    graphics: [
        { id: '', node: 0 },
        { id: 'stem', node: 6 },
    ],
    nodes: [
        { kind: 'graphic', owner: 0, values },
        { kind: 'image', owner: 0, values: { ...values, wrap: 'none', wrapGap: '' } },
        { kind: 'group', owner: 0, values: { ...values, wrapOutline: false } },
        { kind: 'instance', owner: 0, artwork: 0, use: false, values },
        { kind: 'frame', owner: 0, values },
        { kind: 'instance', owner: 0, artwork: 0, use: true, values },
        { kind: 'graphic', owner: 1, values },
    ],
};

const inText = (command: string, options: Record<string, string>): TextObject => ({
    story: 'body',
    figure: 0,
    page: 0,
    command,
    free: options.anchor === 'free',
    inLine: false,
    align: 'center',
    sized: true,
    outlined: false,
    source: [0, 9],
    options: Object.entries(options).map(([name, value]) => [name, value, 0]),
});

/** The editor with `subject` chosen, on the page above or in a text holding `object`. */
function chosen(subject: object | null, object?: TextObject, more: object = {}): EditorState {
    const state = initialState();
    return {
        ...state,
        session: { ...state.session, document: '1', revision: '4' },
        selection: {
            ...state.selection,
            subject: { publication: 'p', page: 1, what: '', ...subject } as Subject,
        },
        publication: { ...state.publication, id: 'p' },
        model: {
            ...state.model,
            publishing: { key: at, graph: { ...graph, ...more } },
            textObjects: object ? { key: at, objects: [object] } : null,
        },
    } as unknown as EditorState;
}
const onPage = (key: string, more: object = {}) => chosen({ kind: 'object', key, ...more });
const written = (object: TextObject, more: object = {}) =>
    chosen({ kind: 'in-text', key: 'body 0' }, object, more);

test('every object text can wrap shows its wrap, on a page, in an artwork or as a decoration', () => {
    const shown = (state: EditorState) => {
        const wrap = textWrap(state);
        return wrap && [wrap.kind, wrap.side, wrap.gap, wrap.off, !!wrap.boxed];
    };
    for (const key of ['#0', '#5', 'stem'])
        assert.deepEqual(shown(onPage(key)), ['bounds', 'left', '3mm', '', false], key);
    assert.deepEqual(shown(onPage('#1')), ['none', 'left', '', '', false]);
    assert.deepEqual(shown(onPage('#2')), ['bounds', 'left', '3mm', '', true]);
    assert.deepEqual(shown(onPage('', { decoration: 3 })), ['bounds', 'left', '3mm', '', false]);
    // A frame's text passes wraps by, but nothing wraps the frame; several rows are no one object.
    assert.equal(shown(onPage('lead')), null);
    assert.equal(shown(onPage('', { rows: ['#0', '#1'] })), null);
    assert.equal(shown(initialState()), null);
});

test('an object in text shows what it writes, and why none can be chosen where it stands', () => {
    const wrap = textWrap(
        written(inText('image', { anchor: 'free', wrap: 'jump', 'wrap-gap': '(top: 2pt)' })),
    )!;
    assert.deepEqual([wrap.kind, wrap.side, wrap.gap], ['jump', 'both', { top: '2pt' }]);
    assert.equal(wrap.off, '');
    assert.equal(wrap.boxed, say('publishing.wrap-boxed-in-text'));
    assert.equal(textWrap(written(inText('image', {})))!.off, say('publishing.wrap-in-line'));
    assert.equal(
        textWrap(written(inText('figure', { anchor: 'top' })))!.off,
        say('publishing.wrap-figure'),
    );
    assert.equal(textWrap(written(inText('contents', {}))), null);
});

test("a gap's sides are the spine's and the outer one on facing pages, unless written otherwise", () => {
    const facing = { pages: [{ id: 'one', side: 'right' }] };
    const free = (gap: string) => inText('image', { anchor: 'free', 'wrap-gap': gap });
    assert.equal(textWrap(written(free('3mm')))!.facing, false);
    assert.equal(textWrap(written(free('3mm'), facing))!.facing, true);
    assert.equal(textWrap(written(free('(left: 3mm)'), facing))!.facing, false);
    assert.equal(textWrap(written(free('(inside: 3mm)')))!.facing, true);
});

test('what was read last stands only while the same object is read again', () => {
    const state = onPage('#0');
    assert.deepEqual(
        { ...wrapReading(state), wrap: null },
        { wrap: null, object: '1 object #0 ', waiting: false },
    );
    const revised = { ...state, session: { ...state.session, revision: '5' } };
    assert.equal(wrapReading(revised).waiting, true);
    assert.equal(wrapReading(revised).object, wrapReading(state).object);
    assert.equal(wrapReading(written(inText('image', {}))).waiting, false);
    const unread = chosen({ kind: 'in-text', key: 'body 0' });
    assert.deepEqual(wrapReading(unread), {
        wrap: null,
        object: '1 in-text body 0',
        waiting: true,
    });
    assert.deepEqual(wrapReading(initialState()), { wrap: null, object: '', waiting: false });
});

test("a change goes to the object's own command, one edge of its gap by name", () => {
    const page = textWrap(onPage('#0'))!;
    const { subject } = page.owner as { subject: unknown };
    assert.deepEqual(wrapChange(page, 'wrap-gap', '2mm', 'left'), {
        command: 'object.wrap',
        arg: { subject, at, field: 'wrap-gap', value: '2mm', edge: 'left' },
    });
    assert.equal(wrapChange(page, 'wrap-gap', '').arg.value, null);
    const text = textWrap(written(inText('image', { anchor: 'free' })))!;
    assert.deepEqual(wrapChange(text, 'wrap-gap', '2mm', 'left'), {
        command: 'object.set-in-text',
        arg: { key: 'body 0', document: '1', name: 'wrap-gap.left', value: '2mm' },
    });
    assert.deepEqual(wrapChange(text, 'wrap', 'none').arg, {
        key: 'body 0',
        document: '1',
        name: 'wrap',
        value: 'none',
    });
});

test('the menus tick the wrap in force and say why a choice cannot be made', async () => {
    const of = (id: string, state: EditorState) => {
        const spec = textWrapSpecs.find((each) => each.id === `object-menu.${id}`)!;
        return [spec.enabled!(state), spec.checked?.(state), spec.says!(state)];
    };
    const group = onPage('#2');
    assert.deepEqual(of('wrap', group), [true, undefined, true]);
    assert.deepEqual(of('wrap-bounds', group), [true, true, true]);
    assert.deepEqual(of('wrap-outline', group), [say('publishing.wrap-boxed'), false, true]);
    const line = written(inText('rectangle', {}));
    assert.deepEqual(of('wrap', line), [say('publishing.wrap-in-line'), undefined, true]);
    assert.deepEqual(of('wrap-jump', line), [say('publishing.wrap-in-line'), false, true]);
    // With nothing to wrap chosen the item says why in its tooltip, as the menu's others do.
    const none = initialState();
    assert.deepEqual(of('wrap', none), [say('commands.select-wrapped'), undefined, false]);
    const run = (id: string, state: EditorState) =>
        textWrapSpecs.find((each) => each.id === `object-menu.${id}`)!.run!({
            state: () => state,
        } as unknown as CommandContext);
    assert.deepEqual(await run('wrap-bounds', group), { kind: 'ok' }, 'in force already');
    assert.equal((await run('wrap-bounds', none))!.kind, 'refused');
});
