import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createObjectStyle } from './object_style';
import './properties.css';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

/** Properties' block for an artwork placed alone on its page, in a document with the artworks `fade` and `shade`. */
async function setup(root: HTMLElement) {
    const { store, writers } = createStore(initialState());
    const ran: string[] = [];
    let refusal = '';
    const ui = {
        store,
        commands: {
            run: async (id: string, { field, value }: Record<string, unknown>) => {
                ran.push(`${id} ${field} ${value}`);
                return refusal ? { kind: 'refused', reason: refusal } : { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    const block = createObjectStyle(ui);
    root.append(block.root);
    const key = { document: '1', revision: '4', publication: 'p' };
    const graph = {
        outcome: 0,
        styles: [],
        owners: ['fade', 'shade'].map((id) => ({ kind: 'artwork', id })),
        nodes: [{ kind: 'artwork', use: 'plate', parent: null, end: 1, effects: {} }],
    };
    writers.session.set({ document: '1', revision: '4' });
    writers.model.set({ publishing: { key, graph: graph as never } });
    const what = { key: '#0', what: 'plate', page: 1, publication: 'p' };
    writers.selection.set({ subject: { kind: 'object', group: false, ...what } as never });
    await settle();
    const field = (test: string) => root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
    return { ran, field, refuse: (reason: string) => (refusal = reason), destroy: block.destroy };
}
const boxOf = (e: Element | null) => e!.getBoundingClientRect();

test('a mask is applied as it is chosen, and one refused goes back and says why', async (root) => {
    const { ran, field, refuse, destroy } = await setup(root);
    const mask = field('object.mask');
    const choose = async (label: string) => {
        mask.querySelector<HTMLElement>('button')!.click();
        await settle();
        const items = [
            ...root.ownerDocument.querySelectorAll<HTMLElement>('[role="menuitemcheckbox"]'),
        ];
        items.find((e) => e.offsetParent && e.textContent!.trim() === label)!.click();
        await settle();
    };
    await choose('fade');
    assert.equal(ran.join(), 'object.appearance mask fade', 'one press on the list, one change');
    refuse('That artwork holds this object.');
    await choose('shade');
    assert.ok(mask.textContent!.includes('That artwork holds this object.'), 'why it was refused');
    assert.equal(mask.querySelector('button')!.textContent, 'None', 'and what holds');
    destroy();
});

test('Object style and Mask stand apart, each label level with its list', async (root) => {
    root.style.width = '250px';
    const { field, destroy } = await setup(root);
    const rows = ['object-style.choice', 'object.mask'].map(field);
    const middle = (e: Element | null) => (boxOf(e).top + boxOf(e).bottom) / 2;
    for (const row of rows) {
        const apart =
            middle(row.querySelector('.kit-field__label')) - middle(row.querySelector('button'));
        assert.ok(Math.abs(apart) <= 1, `${row.dataset.test}: its label ${apart} from its list`);
    }
    const gap = boxOf(rows[1]!).top - boxOf(rows[0]!).bottom;
    assert.ok(gap >= 4, `the two rows stand ${gap} apart`);
    destroy();
});
