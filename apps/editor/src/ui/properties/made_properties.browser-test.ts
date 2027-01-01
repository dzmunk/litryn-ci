import { createEvents } from '../../state/events';
import { initialState, type MadeSubject } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createMadeProperties } from './made_properties';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

function setup() {
    const { store, writers } = createStore(initialState());
    const ran: unknown[] = [];
    const ui = {
        store,
        events: createEvents(),
        commands: {
            run: async (id: string, arg?: unknown, aloud?: boolean) => {
                ran.push([id, arg, aloud]);
                await settle();
                return { kind: 'ok' };
            },
        },
    } as unknown as UiContext;
    return { ui, ran, writers };
}

const plate: MadeSubject = {
    kind: 'made',
    key: 'body 2',
    what: 'plate',
    source: [60, 66],
    file: '',
    page: 3,
    publication: 'p',
};

test('an object a call made names its command, which shows the call in Source', async (root) => {
    const { ui, ran, writers } = setup();
    const made = createMadeProperties(ui);
    root.append(made.root);
    writers.selection.set({ subject: plate });
    await settle();
    const section = made.root.querySelector<HTMLElement>('[data-test="in-text.made"]')!;
    assert.ok(/Made by\s*\\plate/.test(section.textContent ?? ''), 'made by its command');
    const call = section.querySelector<HTMLButtonElement>('[data-test="in-text.made-call"]')!;
    assert.ok(call, 'the command is a control');
    call.click();
    await settle();
    assert.equal(
        JSON.stringify(ran),
        JSON.stringify([['selection.show-in-source', null, true]]),
        'Show in Source, saying why where it cannot',
    );
    made.destroy();
});

test('an object another file writes names that file, with nothing to press', async (root) => {
    const { ui, ran, writers } = setup();
    const made = createMadeProperties(ui);
    root.append(made.root);
    const other: MadeSubject = { ...plate, key: 'part 0', what: 'mark', source: null };
    writers.selection.set({ subject: { ...other, file: 'lib/part.litryn' } });
    await settle();
    const section = made.root.querySelector<HTMLElement>('[data-test="in-text.made"]')!;
    assert.ok(/Made by\s*\\mark/.test(section.textContent ?? ''), 'made by its command');
    const note = section.querySelector('.properties__note')!;
    const written = (file: string) => `Written in ${file}, another file of this book.`;
    assert.equal(note.textContent, written('lib/part.litryn'), 'the file that writes it');
    assert.equal(section.querySelector('[data-test="in-text.made-call"]'), null, 'no control');
    writers.selection.set({ subject: { ...other, key: 'end 0', file: 'lib/end.litryn' } });
    await settle();
    assert.equal(note.textContent, written('lib/end.litryn'), 'the next one chosen, its own');
    assert.equal(ran.length, 0, 'nothing run');
    made.destroy();
});
