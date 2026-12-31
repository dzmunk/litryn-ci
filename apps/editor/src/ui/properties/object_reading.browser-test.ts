import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { watchObject } from './object_reading';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

/** A section with one field, shown for the objects `names` has, under the graph's publication. */
function setup(root: HTMLElement) {
    const { store, writers } = createStore(initialState());
    const section = document.createElement('div');
    const field = document.createElement('input');
    section.append(field);
    root.append(section);
    let names: Record<string, string> = { '#1': 'one', '#2': 'two' };
    watchObject(
        { store } as unknown as UiContext,
        ({ selection: { subject }, model }) => {
            const at = model.publishing?.key;
            const name = subject.kind === 'object' ? names[subject.key] : undefined;
            return at && subject.kind === 'object' && name && at.publication === subject.publication
                ? { key: subject.key, document: at.document, name }
                : null;
        },
        (facts) => {
            section.hidden = !facts;
            if (facts) section.dataset.testKey = facts.name;
        },
        (a, b) => JSON.stringify(a) === JSON.stringify(b),
    );
    const publish = async (publication: string, document = '1') => {
        writers.session.set({ document, revision: '4' });
        writers.publication.set({ id: publication });
        writers.model.set({
            publishing: { key: { document, revision: '4', publication }, graph: {} as never },
        });
        await settle();
    };
    const choose = async (key: string, publication: string) => {
        writers.selection.set({
            subject: key
                ? { kind: 'object', key, what: 'Image', page: 1, publication }
                : { kind: 'nothing' },
        });
        await settle();
    };
    return { section, field, publish, choose, only: (next: typeof names) => void (names = next) };
}

test('an object read again keeps its section in use until the selection follows', async (root) => {
    const { section, field, publish, choose } = setup(root);
    await publish('a');
    assert.ok(section.hidden, 'nothing chosen');
    await choose('#1', 'a');
    assert.ok(!section.hidden, 'the object chosen');
    field.focus();
    field.value = '7.5cm';
    await publish('b');
    assert.ok(!section.hidden, 'its next reading is on its way');
    void section.offsetHeight;
    assert.equal(document.activeElement, field, 'the field keeps the keyboard');
    assert.equal(field.value, '7.5cm', 'and what is typed in it');
    await choose('#1', 'b');
    assert.ok(!section.hidden, 'read again');
    assert.equal(document.activeElement, field, 'the keyboard still there');
});

test('a section goes with its object: none chosen, another, another document, or none read', async (root) => {
    const { section, publish, choose, only } = setup(root);
    await publish('a');
    await choose('#1', 'a');
    await publish('b');
    await choose('', '');
    assert.ok(section.hidden, 'nothing is chosen any more');
    await choose('#1', 'b');
    await publish('c');
    await choose('#2', 'b');
    assert.ok(section.hidden, 'another object is never shown by the one before it');
    await choose('#1', 'c');
    assert.equal(section.dataset.testKey, 'one', 'shown again');
    await publish('d', '2');
    assert.ok(section.hidden, 'another document has another object of that key');
    await choose('#1', 'd');
    only({});
    await publish('e', '2');
    await choose('#1', 'e');
    assert.ok(section.hidden, 'the reading has no such object');
});
