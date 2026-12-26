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

test('a call written in another file is named, with nothing to press', async (root) => {
    const { ui, ran, writers } = setup();
    const made = createMadeProperties(ui);
    root.append(made.root);
    writers.selection.set({ subject: { ...plate, key: 'part 0', what: 'mark', source: null } });
    await settle();
    const section = made.root.querySelector<HTMLElement>('[data-test="in-text.made"]')!;
    assert.ok(/Made by\s*\\mark/.test(section.textContent ?? ''), 'made by its command');
    assert.ok(
        /a file this document includes/.test(section.textContent ?? ''),
        'its call is in another file',
    );
    assert.equal(section.querySelector('[data-test="in-text.made-call"]'), null, 'no control');
    assert.equal(ran.length, 0, 'nothing run');
    made.destroy();
});
