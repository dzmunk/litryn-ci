import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createGroupProperties } from './group_properties';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const q = (numerator: string, denominator = '1', negative = false) => ({
    numerator,
    denominator,
    negative,
});

/** What a group writing nothing reads as. */
const NONE = {
    arrange: 'none',
    opacity: null,
    rotation: null,
    feather: null,
    gap: null,
    clipId: '',
    maskId: '',
    contentAlign: 'center',
};
const group = (values: object = {}, matrix = false) => ({
    kind: 'group',
    effects: { matrix },
    values: { ...NONE, ...values },
});

function setup(root: HTMLElement, nodes: object[]) {
    const { store, writers } = createStore(initialState());
    const ran: string[] = [];
    let refusal = '';
    const ui = {
        store,
        commands: {
            run: async (id: string, { field, part, value }: Record<string, never>) => {
                ran.push([id, field, part, JSON.stringify(value)].filter(Boolean).join(' '));
                return refusal ? { kind: 'refused', reason: refusal } : { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    const props = createGroupProperties(ui);
    root.append(props.root);
    const key = { document: '1', revision: '4', publication: 'p' };
    const graph = { outcome: 0, shapes: [], owners: [], values: [], nodes };
    const read = () =>
        writers.model.set({ publishing: { key: { ...key }, graph: graph as never } });
    const select = async (index: number) => {
        writers.selection.set({
            subject: {
                kind: 'object',
                key: '#' + index,
                what: 'Group',
                group: true,
                page: 1,
                publication: 'p',
            },
        });
        await settle();
    };
    writers.session.set({ document: '1', revision: '4' });
    read();
    const row = (name: string) =>
        root.querySelector<HTMLElement>('[data-test="group.' + name + '"]')!;
    const field = (name: string) => row(name).querySelector<HTMLInputElement>('input')!;
    const give = async (name: string, value: string) => {
        field(name).value = value;
        field(name).dispatchEvent(new Event('change'));
        await settle();
    };
    const error = () => {
        const line = root.querySelector<HTMLElement>('[data-test="group.error"]')!;
        return line.hidden ? '' : line.textContent;
    };
    const refuse = (reason: string) => void (refusal = reason);
    return { select, read, row, field, give, error, refuse, writers, props, ran };
}

test('a width given alone stands and says so until its height is given', async (root) => {
    const { select, read, field, give, error, ran } = setup(root, [group(), group()]);
    await select(0);
    await give('width', '2in');
    assert.equal(ran.length, 0, 'a width alone is no box');
    assert.equal(error(), 'Give both width and height, or neither.', 'it says what is missing');
    read();
    await settle();
    assert.equal(field('width').value, '2in', 'a reading leaves it');
    await give('height', '1in');
    const box = JSON.stringify([q('2'), q('1')]);
    assert.equal(ran.join(), `group.set box ${box}`, 'the two are one change');
    assert.equal(error(), '', 'both given, nothing is missing');
    await select(1);
    await give('width', '3in');
    await select(0);
    assert.equal(field('width').value, '', 'another group shows its own');
    assert.equal(error(), '', 'and says nothing of the first');
});

test('a group shows its lengths in one unit and takes a turn typed as a fraction', async (root) => {
    const shown = group({
        position: [q('1', '4'), q('3', '10')],
        gap: q('5', '127'),
        arrange: 'row',
        rotation: q('1', '3', true),
    });
    const { select, field, give, error, refuse, ran } = setup(root, [shown]);
    await select(0);
    const lengths = ['x', 'y', 'gap'].map((name) => field(name).value).join(' ');
    assert.equal(lengths, '6.35mm 7.62mm 1mm', 'the unit that writes them all');
    assert.equal(field('rotation').value, '-1/3', 'no decimal is it');
    assert.equal(field('scale-x').placeholder, '100', 'what holds where nothing is written');
    await give('rotation', '22.5');
    const turn = JSON.stringify(q('45', '2'));
    assert.equal(ran.join(), `group.set rotation ${turn}`, 'the angle as typed');
    refuse('This group cannot turn.');
    await give('rotation', '7');
    assert.equal(error(), 'This group cannot turn.', 'why, under the field');
    assert.equal(field('rotation').value, '22.5', 'a refused turn gives way to the one before');
});

test('an effect is turned on by its switch or by any of its fields', async (root) => {
    const { select, row, field, give, ran } = setup(root, [group()]);
    await select(0);
    const shadow = row('shadow-on') as HTMLElement & { checked: boolean };
    assert.equal(shadow.checked, false, 'the group has no shadow');
    assert.equal(field('shadow-blur').placeholder, '1mm', 'what a shadow turned on has');
    shadow.click();
    await settle();
    assert.equal(ran.pop()!, 'group.set shadow effect true', 'its switch makes one');
    await give('glow-blur', '3');
    const blur = JSON.stringify(q('15', '127'));
    assert.equal(ran.pop()!, `group.set glow blur ${blur}`, 'in the unit the field shows');
});

test('a fit is offered once the group has a width and a height', async (root) => {
    const { select, row } = setup(root, [group(), group({ box: [q('2'), q('1')] })]);
    const offered = () => !row('fit').querySelector('button')!.disabled;
    await select(0);
    assert.ok(!offered(), 'nothing to scale into');
    await select(1);
    assert.ok(offered(), 'its box');
});

test('a matrix stands in place of the named operations until it is removed', async (root) => {
    const { select, row, field, writers, props, ran } = setup(root, [group({}, true)]);
    await select(0);
    assert.ok(field('x').disabled && field('skew-y').disabled, 'the matrix places and skews');
    assert.ok(!row('matrix').hidden && !field('opacity').disabled, 'opacity is its own');
    row('matrix').click();
    await settle();
    assert.equal(ran.join(), 'group.set matrix null', 'removing it is one change');
    writers.selection.set({ subject: { kind: 'nothing' } });
    await settle();
    assert.ok(props.root.hidden, 'nothing selected, nothing to change');
    row('matrix').click();
    assert.equal(ran.length, 1, 'a hidden group takes no change');
    props.destroy();
});
