import { createEvents } from '../../state/events';
import { initialState, type Outcome, type Subject } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { make } from '../kit/dom';
import { textField } from '../kit/field';
import type { UiContext } from '../shell/context';
import { committer, refusal, showValue } from './field_commit';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
const REFUSED: Outcome = { kind: 'refused', reason: 'No.' };
const object = (key: string, publication = '1'): Subject => ({
    kind: 'object',
    key,
    what: 'Text frame',
    page: 1,
    publication,
});

/** A width field of the object chosen, whose section also has a choice of its own (`part`). */
function setup(root: HTMLElement) {
    const { store, writers } = createStore(initialState());
    const answers: ((outcome: Outcome) => void)[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: { run: () => new Promise<Outcome>((resolve) => answers.push(resolve)) },
    } as unknown as UiContext;
    let part = 0;
    const commit = committer(ui, 'publishing', () => part);
    const error = refusal(make('p'));
    const field = textField({
        label: 'Width',
        onCommit: (value) => commit(field, 'object.set-frame', { value }, error),
    });
    root.append(field.element, error.element);
    const choose = (subject: Subject) =>
        writers.selection.set({ ...store.get().selection, subject });
    /** A reading of what is chosen now, at `revision`. */
    const read = (value: string, revision = store.get().session.revision!) => {
        const key = { document: '1', revision, publication: revision };
        writers.model.set({ publishing: { key, graph: {} as never } });
        showValue(field, value);
    };
    writers.session.set({ document: '1', revision: '1' });
    choose(object('a'));
    read('1in');
    return {
        give(value: string) {
            field.control.value = value;
            field.control.dispatchEvent(new Event('change'));
        },
        read,
        shown: () => field.control.value,
        choose,
        show: (next: number) => void (part = next),
        land: (revision: string) => writers.session.set({ revision }),
        async answer(outcome: Outcome) {
            answers.shift()!(outcome);
            for (let i = 0; i < 3; i++) await settle();
        },
    };
}

test('a value given stands until it is read back, whatever is read meanwhile', async (root) => {
    const p = setup(root);
    p.give('2in');
    p.land('2');
    p.choose(object('a', '2'));
    p.read('1in');
    assert.equal(p.shown(), '2in', 'the reading of another change is of what stood before');
    p.land('3');
    await p.answer({ kind: 'ok' });
    assert.equal(p.shown(), '2in', 'written, not yet read');
    p.read('1in', '2');
    assert.equal(p.shown(), '2in', 'the reading before it, shown again, neither');
    p.read('2.0in');
    assert.equal(p.shown(), '2.0in', 'its own reading shows');
    p.read('1.5in');
    assert.equal(p.shown(), '1.5in', 'and every one after it');
    p.give('9in');
    p.read('2.5in');
    await p.answer(REFUSED);
    assert.equal(p.shown(), '2.5in', 'refused, what was read last shows');
});

test('a value given for one subject never shows for another chosen meanwhile', async (root) => {
    const p = setup(root);
    p.give('2in');
    p.choose(object('b'));
    p.read('5in');
    assert.equal(p.shown(), '5in', 'the object chosen shows its own');
    await p.answer(REFUSED);
    assert.equal(p.shown(), '5in', 'the other’s refusal changes nothing here');
    p.give('6in');
    p.show(1);
    p.read('7in');
    assert.equal(p.shown(), '7in', 'nor does it for another part of the same object');
    await p.answer({ kind: 'ok' });
    assert.equal(p.shown(), '7in', 'written or not');
});
