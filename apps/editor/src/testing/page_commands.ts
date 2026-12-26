// The editor's commands, and a clipboard that keeps what is written to it, for the tests of what is
// pressed on the page (testing/held_completion.ts).
import { createRegistry, type CommandContext } from '../commands/registry';
import { commandSpecs } from '../commands/specs';
import { createEvents } from '../state/events';
import { initialState } from '../state/slices';
import { createStore } from '../state/store';

/** The editor's commands over the session and the page. */
export function commandsOver(services: object, message: (text: string) => void) {
    const {
        store,
        writers: { workspace, feedback },
    } = createStore(initialState());
    const context = {
        services,
        workspace,
        state: () => store.get(),
        events: createEvents(),
        notify: message,
    } as unknown as CommandContext;
    return createRegistry(commandSpecs, context, store, feedback);
}

/** What was copied or cut. */
export const clipboard: string[] = [];
Object.defineProperty(globalThis, 'navigator', {
    value: { clipboard: { writeText: async (text: string) => void clipboard.push(text) } },
    configurable: true,
});
