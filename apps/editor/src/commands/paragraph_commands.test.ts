import { test } from 'node:test';
import assert from 'node:assert/strict';
import { textSpecs } from './text_specs';
import type { CommandContext } from './registry';
import { ChangeRefused } from '../core/session_publishing';
import { run, settings, setup } from '../testing/paragraph_commands_fixture';

test('a field is written on the caret’s paragraph at the current revision', async () => {
    const { context, changes } = setup();
    const set = { field: 'word-spacing.max', value: '140', document: '1' };
    assert.deepEqual(await run('paragraph.set', context, set), { kind: 'ok' });
    assert.deepEqual(changes, [
        {
            change: {
                kind: 'paragraph-composition',
                target: ['t'],
                field: 'word-spacing.max',
                inherit: false,
                value: '140%',
            },
            document: '1',
            revision: '4',
        },
    ]);
    await run('paragraph.set', context, { field: 'direction', value: '2', document: '1' });
    assert.equal((changes[1]!.change as { value: unknown }).value, 2);
});

test('line spacing writes exact multiples of the caret paragraph’s own type size', async () => {
    for (const [id, numerator] of [
        ['type.single', '6'],
        ['type.one-half', '9'],
        ['type.double', '12'],
    ] as const) {
        const { context, changes } = setup();
        const spec = textSpecs.find((entry) => entry.id === id);
        assert(spec?.run);
        assert.deepEqual(await spec.run(context, undefined), { kind: 'ok' });
        assert.deepEqual(changes[0]!.change, {
            kind: 'paragraph-fields',
            action: 'set',
            target: ['t'],
            paragraph: {
                field: 'leading',
                inherit: false,
                unit: 'em',
                value: { numerator, denominator: '5' },
            },
        });
    }
});

test('Reset removes the paragraph’s own value; a style is given by name', async () => {
    const { context, changes } = setup();
    await run('paragraph.reset', context, { field: 'align', document: '1' });
    assert.deepEqual(changes[0]!.change, {
        kind: 'paragraph-composition',
        target: ['t'],
        field: 'align',
        inherit: true,
    });
    await run('paragraph.set-style', context, { style: 'Body', document: '1' });
    assert.deepEqual(changes[1]!.change, { kind: 'paragraph-style', style: 'Body', target: ['t'] });
});

test('None removes the style the paragraph names itself; one written round it stays', async () => {
    const { context, changes, session } = setup({ style: 3 });
    assert.deepEqual(await run('paragraph.set-style', context, { style: '', document: '1' }), {
        kind: 'ok',
    });
    assert.deepEqual(changes[0]!.change, {
        kind: 'paragraph-fields',
        target: ['t'],
        action: 'remove-style',
    });
    session.changePublishing = async () => {
        throw new ChangeRefused('refused');
    };
    const outcome = await run('paragraph.set-style', context, { style: '', document: '1' });
    assert.match((outcome as { reason: string }).reason, /written round it/);
});

test("Source's caret writes the paragraph its reading maps it to on the page", async () => {
    const { context, changes } = setup({ onPage: false, mapped: ['m'] });
    const set = { field: 'hyphenate', value: '0', document: '1' };
    assert.deepEqual(await run('paragraph.set', context, set), { kind: 'ok' });
    assert.deepEqual((changes[0]!.change as { target: string[] }).target, ['m']);
});

test('a field over several paragraphs is one change; their style is chosen one at a time', async () => {
    const { context, changes } = setup({ paragraphs: 2 });
    const set = { field: 'hyphenate', value: '0', document: '1' };
    assert.deepEqual(await run('paragraph.set', context, set), { kind: 'ok' });
    assert.equal(changes.length, 1);
    const style = await run('paragraph.set-style', context, { style: 'Body', document: '1' });
    assert.match((style as { reason: string }).reason, /one paragraph/);
    assert.equal(changes.length, 1);
});

test('no mapped caret, several paragraphs given a style or a bad value refuse with no change', async () => {
    const reason = async (context: CommandContext, arg: object, id = 'paragraph.set') =>
        ((await run(id, context, arg)) as { reason: string }).reason;
    const hyphenate = { field: 'hyphenate', value: '0', document: '1' };
    const source = setup({ onPage: false });
    assert.match(await reason(source.context, hyphenate), /could not be read/);
    const several = setup({ paragraphs: 2 });
    assert.match(
        await reason(several.context, { style: 'Body', document: '1' }, 'paragraph.set-style'),
        /one paragraph/,
    );
    const values = setup();
    assert.match(
        await reason(values.context, { field: 'word-spacing.min', value: '120', document: '1' }),
        /min ≤ desired ≤ max/,
    );
    assert.match(
        await reason(values.context, { field: 'profile', value: 'da', document: '1' }),
        /not a paragraph setting/,
    );
    assert.match(
        await reason(values.context, { field: 'composer', value: '1', document: '1' }),
        /paragraph's style/,
    );
    assert.match(
        await reason(values.context, { field: 'keep-with-next', value: '-1', document: '1' }),
        /whole line count/,
    );
    assert.match(
        await reason(values.context, { field: 'direction', value: '0', document: '1' }),
        /listed values/,
    );
    assert.match(
        await reason(values.context, { style: '', document: '1' }, 'paragraph.set-style'),
        /takes no style/,
    );
    const moved = setup();
    moved.session.current = { document: '2', revision: '1' };
    assert.match(await reason(moved.context, hyphenate), /Another document/);
    for (const { changes } of [source, several, values, moved]) assert.equal(changes.length, 0);
});

test('composition or typing still under way refuses', async () => {
    const { context, flags, changes } = setup();
    flags.composing = true;
    const outcome = (await run('paragraph.set', context, {
        field: 'hyphenate',
        value: '1',
        document: '1',
    })) as { kind: string };
    assert.equal(outcome.kind, 'refused');
    flags.composing = false;
    flags.continuation = true;
    assert.equal(
        (
            (await run('paragraph.reset', context, { field: 'align', document: '1' })) as {
                kind: string;
            }
        ).kind,
        'refused',
    );
    assert.equal(changes.length, 0);
});

test('the paragraph’s own fields go into its style, into a new style, or away', async () => {
    const { context, changes } = setup();
    const styled = { ...settings, style: 2, styleMixed: false };
    (context.services.queries as { paragraph: () => Promise<unknown> }).paragraph = async () =>
        styled;
    await run('paragraph.update-style', context, { document: '1' });
    await run('paragraph.clear-overrides', context, { document: '1' });
    await run('paragraph.new-style', context, { style: 'Lead', document: '1' });
    assert.deepEqual(
        changes.map((c) => c.change),
        [
            { kind: 'paragraph-fields', target: ['t'], action: 'update-style' },
            { kind: 'paragraph-fields', target: ['t'], action: 'clear' },
            { kind: 'paragraph-fields', target: ['t'], action: 'new-style', style: 'Lead' },
        ],
    );
    const refusedName = await run('paragraph.new-style', context, { style: '9x', document: '1' });
    assert.equal((refusedName as { kind: string }).kind, 'refused');
    // A paragraph without a style of its own has none to update.
    (context.services.queries as { paragraph: () => Promise<unknown> }).paragraph = async () => ({
        ...settings,
        style: 0,
    });
    const none = await run('paragraph.update-style', context, { document: '1' });
    assert.equal((none as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 3);
});

test('a text property, a paragraph field and a box option are set or removed on the paragraph', async () => {
    const { context, changes } = setup();
    const set = (field: string, value: string) =>
        run('paragraph.set', context, { field, value, document: '1' });
    await set('font-size', '14pt');
    await set('color', 'rust');
    await set('first-indent', '-0.25in');
    await set('break-before', 'page');
    await set('keep-together', 'true');
    await set('fill', 'linen');
    await set('inset', '6pt');
    await set('space-after', 'gutter * 2');
    await run('paragraph.reset', context, { field: 'italic', document: '1' });
    await run('paragraph.reset', context, { field: 'space-before', document: '1' });
    await run('paragraph.reset', context, { field: 'fill', document: '1' });
    const fields = (part: object) => ({
        kind: 'paragraph-fields',
        target: ['t'],
        action: 'set',
        ...part,
    });
    const inches = (numerator: string, denominator: string) => ({ numerator, denominator });
    assert.deepEqual(
        changes.map((c) => c.change),
        [
            {
                property: {
                    field: 'font-size',
                    inherit: false,
                    value: inches('7', '36'),
                    unit: 'pt',
                },
            },
            { property: { field: 'color', inherit: false, text: 'rust' } },
            {
                paragraph: {
                    field: 'first-indent',
                    inherit: false,
                    value: inches('1', '4'),
                    unit: 'in',
                    negative: true,
                },
            },
            { paragraph: { field: 'break-before', inherit: false, breakBefore: 'page' } },
            { paragraph: { field: 'keep-together', inherit: false, count: 1 } },
            { box: { field: 'fill', value: 'linen' } },
            { box: { field: 'inset', value: '6' } },
            { bound: { field: 'space-after', value: 'gutter * 2' } },
            { property: { field: 'italic', inherit: true } },
            { paragraph: { field: 'space-before', inherit: true } },
            { box: { field: 'fill', value: '' } },
        ].map(fields),
    );
    // The first line's style names the style it takes.
    await set('first-line-style', 'Lead');
    assert.deepEqual(changes[11]!.change, {
        ...fields({}),
        paragraph: { field: 'first-line-style', inherit: false, name: 'Lead' },
    });
});

test('an inset side is set and reset alone', async () => {
    const { context, changes } = setup();
    await run('paragraph.set', context, { field: 'inset-top', value: '0pt', document: '1' });
    await run('paragraph.reset', context, { field: 'inset-left', document: '1' });
    assert.deepEqual(
        changes.map((c) => c.change),
        [
            { box: { field: 'inset-top', value: '0' } },
            { box: { field: 'inset-left', value: '' } },
        ].map((part) => ({ kind: 'paragraph-fields', target: ['t'], action: 'set', ...part })),
    );
});

test('a rule is set, its width written in points, and Reset takes its paint or its width away', async () => {
    const { context, changes } = setup();
    await run('paragraph.set', context, { field: 'rule-top', value: 'black', document: '1' });
    await run('paragraph.set', context, { field: 'rule-top-width', value: '0.5pt', document: '1' });
    await run('paragraph.reset', context, { field: 'rule-top', document: '1' });
    await run('paragraph.reset', context, { field: 'rule-top-width', document: '1' });
    assert.deepEqual(
        changes.map((c) => (c.change as { box: unknown }).box),
        [
            { field: 'rule-top', value: 'black' },
            { field: 'rule-top-width', value: '0.5' },
            { field: 'rule-top', value: '' },
            { field: 'rule-top-width', value: '' },
        ],
    );
});

test('a list field writes its option on the list round the paragraph, spelled as Source does', async () => {
    const { context, changes } = setup();
    assert.deepEqual(
        await run('paragraph.set', context, {
            field: 'list.marker-gap',
            value: '4',
            document: '1',
        }),
        { kind: 'ok' },
    );
    assert.deepEqual(
        await run('paragraph.reset', context, { field: 'list.marker', document: '1' }),
        {
            kind: 'ok',
        },
    );
    assert.deepEqual(
        changes.map((c) => c.change),
        [
            {
                kind: 'paragraph-fields',
                target: ['t'],
                action: 'set',
                list: { field: 'marker-gap', value: '4pt' },
            },
            {
                kind: 'paragraph-fields',
                target: ['t'],
                action: 'set',
                list: { field: 'marker', value: '' },
            },
        ],
    );
    const refused = await run('paragraph.set', context, {
        field: 'list.numbering',
        value: 'Step',
        document: '1',
    });
    assert.equal((refused as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 2, 'a numbering without {n} writes nothing');
});

test('a numbered element’s own numbering, start and style are written on it', async () => {
    const { context, changes } = setup();
    const counted = { element: 'heading', level: 1, kind: '', number: 'I', own: [], style: null };
    const withState = Object.assign(context, {
        state: () => ({ model: { paragraph: { counted } } }),
    }) as unknown as CommandContext;
    const set = (field: string, value: string) =>
        run('paragraph.set', withState, { field, value, document: '1' });
    await set('counted.own-numbering', 'roman');
    await set('counted.start', '4');
    await set('counted.style', 'house.appendix');
    await run('paragraph.reset', withState, { field: 'counted.style', document: '1' });
    assert.deepEqual(
        changes.map((c) => (c.change as { counted: unknown }).counted),
        [
            { field: 'numbering', value: 'roman' },
            { field: 'start', value: '4' },
            { field: 'style', value: 'house.appendix' },
            { field: 'style', value: '' },
        ],
    );
    for (const wrong of ['2nd', 'a, start: 2', 'house.'])
        assert.equal(((await set('counted.style', wrong)) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 4, 'what is no style’s name writes nothing');
});

test('a caption’s label separator is written as typed, spaces kept, in its kind’s style', async () => {
    const { context, changes } = setup();
    const counted = {
        element: 'figure',
        level: 0,
        kind: '',
        number: 'Figure 1',
        own: [],
        style: null,
        caption: [],
    };
    const withState = Object.assign(context, {
        state: () => ({ model: { paragraph: { counted } } }),
    }) as unknown as CommandContext;
    const set = (value: string) =>
        run('paragraph.set', withState, { field: 'counted.label-separator', value, document: '1' });
    await set(': ');
    await run('paragraph.reset', withState, { field: 'counted.label-separator', document: '1' });
    assert.deepEqual(
        changes.map((c) => (c.change as { countedKind: unknown }).countedKind),
        [
            { field: 'label-separator', value: ': ' },
            { field: 'label-separator', value: '' },
        ],
    );
    for (const wrong of ['0123456789abcdef', 'a\tb'])
        assert.equal(((await set(wrong)) as { kind: string }).kind, 'refused');
    assert.equal(changes.length, 2, 'too long or a control character writes nothing');
});

test('Change for All Readers writes the shared value’s definition', async () => {
    const { context, changes } = setup();
    assert.deepEqual(
        await run('value.set', context, { value: 'gap', expression: ' 8pt ', document: '1' }),
        { kind: 'ok' },
    );
    assert.deepEqual(changes, [
        {
            change: { kind: 'value-set', value: 'gap', expression: '8pt' },
            document: '1',
            revision: '4',
        },
    ]);
});
