import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createGroupProperties } from './group_properties';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

function setup(root: HTMLElement) {
    const { store, writers } = createStore(initialState());
    const ran: string[] = [];
    const ui = {
        store,
        commands: {
            run: async (id: string) => {
                ran.push(id);
                return { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    const props = createGroupProperties(ui);
    root.append(props.root);
    const key = { document: '1', revision: '4', publication: 'p' };
    const node = (matrix: boolean) => ({
        kind: 'group',
        effects: { matrix },
        values: {
            arrange: 'none',
            opacity: null,
            rotation: null,
            feather: null,
            gap: null,
            clipId: '',
            maskId: '',
            contentAlign: 'center',
        },
    });
    const graph = {
        outcome: 0,
        shapes: [],
        owners: [],
        values: [],
        nodes: [node(false), node(true)],
    };
    const select = (index: number) =>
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
    writers.session.set({ document: '1', revision: '4' });
    writers.model.set({ publishing: { key, graph: graph as never } });
    return { select, graph, key, writers, props, ran };
}

test('group fields keep drafts only for their owner and matrix replaces named operations', async (root) => {
    const { select, graph, key, writers, props, ran } = setup(root);
    select(0);
    await settle();
    const field = (name: string) =>
        root.querySelector<HTMLInputElement>('[data-test="group.' + name + '"]')!;
    const x = field('x');
    x.value = '1/2';
    x.dispatchEvent(new Event('change'));
    assert.equal(ran.length, 0, 'x alone is no translation');
    writers.model.set({ publishing: { key: { ...key }, graph: graph as never } });
    await settle();
    assert.equal(x.value, '1/2', 'an unchanged reading keeps the draft');
    select(1);
    await settle();
    assert.equal(x.value, '', 'another group drops the draft');
    assert.ok(x.disabled && field('skew-y').disabled, 'matrix takes the place of X and skew');
    assert.ok(
        !field('matrix').hidden && !field('opacity').disabled,
        'matrix is removable and opacity independent',
    );
    field('matrix').click();
    assert.equal(ran.join(), 'group.set', 'remove matrix is one change');
    writers.selection.set({ subject: { kind: 'nothing' } });
    await settle();
    assert.ok(props.root.hidden, 'a different subject hides the inspector');
    field('matrix').click();
    assert.equal(ran.length, 1, 'a hidden group cannot be changed');
    props.destroy();
});
