import type { Outcome, TextObject } from '../../state/slices';
import { assert, test } from '../../testing/browser_harness';
import { control, field, rect, settle, setup } from '../../testing/in_text_fixture';
import { createObjectWrap } from './object_wrap';

const key = { document: '1', revision: '4', publication: 'p' };
const free = (options: Record<string, string>): TextObject => ({
    ...rect,
    options: Object.entries({ anchor: 'free', ...options }).map(([name, value]) => [
        name,
        value,
        0,
    ]),
});

/** Properties' Text wrap with `object` chosen, one standing in text. */
async function opened(
    root: HTMLElement,
    object: TextObject,
    answer: Outcome = { kind: 'ok' },
    more: object = {},
) {
    const { ui, ran, select, writers } = setup(answer);
    const wrap = createObjectWrap(ui);
    root.append(wrap.root);
    const read = (...objects: TextObject[]) => writers.model.set({ textObjects: { key, objects } });
    const { graph } = ui.store.get().model.publishing!;
    writers.model.set({ publishing: { key, graph: { ...graph, ...more } as never } });
    read(object);
    select(object);
    await settle();
    const shown = () =>
        ['choice', 'side', 'gap', 'gap-top', 'gap-left', 'gap-inside', 'note']
            .filter((name) => field(root, `wrap.${name}`).getClientRects().length > 0)
            .join(' ');
    return { ran, read, wrap, select, shown };
}

/** Types `value` in a field, as a person leaving it does. */
function type(root: HTMLElement, test: string, value: string) {
    const input = control(root, test);
    input.value = value;
    input.dispatchEvent(new Event('change'));
}
const values = (root: HTMLElement, names: string) =>
    names
        .split(' ')
        .map((name) => control(root, `wrap.${name}`).value)
        .join();
const wrote = (ran: unknown[]) =>
    ran
        .map((each) => {
            const [, { name, value }] = each as [string, Record<string, string>];
            return `${name}: ${value}`;
        })
        .join(' | ');

test('Side and Gap show only where the wrap uses them', async (root) => {
    const { read, wrap, shown } = await opened(root, free({}));
    assert.equal(shown(), 'choice', 'no wrap');
    assert.equal(values(root, 'choice'), 'none', 'the default');
    read(free({ wrap: 'bounds' }));
    await settle();
    assert.equal(shown(), 'choice side gap', 'text beside it');
    assert.equal(values(root, 'choice side gap'), 'bounds,both,', 'as written, or its default');
    read(free({ wrap: 'jump', 'wrap-side': 'left', 'wrap-gap': '3mm' }));
    await settle();
    assert.equal(shown(), 'choice gap', 'text above and below has no side');
    assert.equal(values(root, 'gap'), '3mm', 'in its own unit');
    wrap.destroy();
});

test('a gap is one length until its link opens a field to each edge', async (root) => {
    const { ran, read, wrap, shown } = await opened(
        root,
        free({ wrap: 'bounds', 'wrap-gap': '3mm' }),
    );
    type(root, 'wrap.gap', '4');
    await settle();
    assert.equal(wrote(ran.splice(0)), 'wrap-gap: 4mm', "a bare number is in the gap's own unit");
    const link = field(root, 'wrap.gap-linked');
    assert.equal(link.getAttribute('aria-pressed'), 'true', 'linked');
    link.click();
    assert.equal(shown(), 'choice side gap gap-top gap-left', 'a field to each edge');
    assert.equal(ran.length, 0, 'opening them writes nothing');
    assert.equal(values(root, 'gap-top gap-bottom gap-left gap-right'), '3mm,3mm,3mm,3mm', 'each');
    type(root, 'wrap.gap-left', '1');
    await settle();
    assert.equal(wrote(ran.splice(0)), 'wrap-gap.left: 1mm', 'that edge alone');
    read(free({ wrap: 'bounds', 'wrap-gap': '(top: 3mm, bottom: 3mm, left: 1mm, right: 3mm)' }));
    await settle();
    assert.ok(field(root, 'wrap.gap').hasAttribute('data-mixed'), 'they differ');
    assert.equal(values(root, 'gap gap-left gap-right'), ',1mm,3mm', 'and are shown so');
    link.click();
    await settle();
    assert.equal(wrote(ran.splice(0)), 'wrap-gap: 3mm', "linked again, every side takes the top's");
    read(free({ wrap: 'bounds', 'wrap-gap': '3mm' }));
    await settle();
    assert.equal(shown(), 'choice side gap', 'one length again');
    link.click();
    type(root, 'wrap.gap-top', '');
    await settle();
    assert.equal(wrote(ran.splice(0)), 'wrap-gap.top: 0pt', 'an edge emptied keeps no gap');
    type(root, 'wrap.gap', '');
    await settle();
    assert.equal(wrote(ran), 'wrap-gap: ', 'the gap emptied takes the option out');
    wrap.destroy();
});

test('an object chosen opens its gap as it is written, then as the person leaves it', async (root) => {
    const byEdge = free({ wrap: 'jump', 'wrap-gap': '(top: 3mm)' });
    const even = (gap: string) => ({ ...free({ wrap: 'jump', 'wrap-gap': gap }), figure: 2 });
    const { read, wrap, select, shown } = await opened(root, byEdge);
    assert.equal(shown(), 'choice gap gap-top gap-left', 'written by edge');
    assert.equal(values(root, 'gap-top gap-left'), '3mm,', 'an edge unwritten keeps none');
    read(byEdge, even('3mm'));
    select(even('3mm'));
    await settle();
    assert.equal(shown(), 'choice gap', 'one length on another object');
    field(root, 'wrap.gap-linked').click();
    read(byEdge, even('4mm'));
    await settle();
    assert.equal(shown(), 'choice gap gap-top gap-left', 'opened by hand, its fields stand');
    assert.equal(values(root, 'gap gap-left'), '4mm,4mm', 'and take what is read');
    select(byEdge);
    await settle();
    select(even('4mm'));
    await settle();
    assert.equal(shown(), 'choice gap', 'chosen again: as it is written');
    wrap.destroy();
});

test("on facing pages a gap's sides are the spine's and the outer one", async (root) => {
    const { ran, wrap, shown } = await opened(
        root,
        free({ wrap: 'bounds', 'wrap-gap': '3mm' }),
        { kind: 'ok' },
        { pages: [{ id: 'one', side: 'right' }] },
    );
    field(root, 'wrap.gap-linked').click();
    assert.equal(shown(), 'choice side gap gap-top gap-inside', 'inside and outside');
    type(root, 'wrap.gap-outside', '1cm');
    await settle();
    assert.equal(wrote(ran), 'wrap-gap.outside: 1cm', 'by its name');
    wrap.destroy();
});

test('where no text can wrap the object the choice says why, and a refusal shows', async (root) => {
    const inLine = { ...rect, free: false, inLine: true, options: [] };
    const reason = 'Gap -1pt: a wrap is written wrongly.';
    const { read, wrap, shown } = await opened(root, inLine, { kind: 'refused', reason });
    assert.equal(shown(), 'choice note', 'its reason under it');
    assert.ok((control(root, 'wrap.choice') as HTMLButtonElement).disabled, 'nothing to choose');
    read(free({ wrap: 'jump' }));
    await settle();
    assert.equal(shown(), 'choice gap', 'free again');
    type(root, 'wrap.gap', '-1pt');
    await settle();
    await settle();
    assert.ok(root.textContent!.includes(reason), 'the refusal in words');
    assert.equal(control(root, 'wrap.gap').getAttribute('aria-invalid'), 'true', 'at its field');
    wrap.destroy();
});
