// A command context whose session is at revision 4 of document 1 while the reading it holds is
// older: the reading a command asks for is held open until `land`, for the tests of what a field
// or menu pressed meanwhile does (commands/pressed.ts).
import type { CommandContext } from '../commands/registry';
import { createEvents } from '../state/events';

export type Read = {
    key: { document: string; revision: string; publication: string };
    graph: unknown;
};
/** A reading of document 1 at `revision`, on publication `publication`. */
export const reading = (revision: string, graph: unknown, publication = 'p'): Read => ({
    key: { document: '1', revision, publication },
    graph,
});

/** The context, each change its session was asked for, the selection's subject in `read`, its
 * events, `asked` once the reading is asked for, and `land`, which gives that reading `now`. */
export function heldReading(held: Read, now: Read) {
    const changes: [Record<string, unknown>, string, string][] = [];
    const read = { subject: null as unknown, publishing: held };
    let asked = () => {};
    const askedFor = new Promise<void>((resolve) => (asked = resolve));
    let land = () => {};
    const events = createEvents();
    const session = {
        current: { document: '1', revision: '4' },
        pending: [],
        busy: false,
        wantedRender: false,
        renderSchedule: { pending: false },
        disconnected: false,
        waitSlot: async () => {},
        changePublishing: async (
            intent: Record<string, unknown>,
            document: string,
            revision: string,
        ) => void changes.push([intent, document, revision]),
    };
    const context = {
        state: () => ({
            session: { document: '1' },
            selection: { subject: read.subject },
            model: { publishing: read.publishing },
        }),
        notify() {},
        events,
        services: {
            session,
            input: { continuation: { active: false }, interrupt() {} },
            source: { composing: false },
            publication: { frame: {}, upToDate: () => true },
            onPage: () => false,
            queries: {
                publishing() {
                    asked();
                    return new Promise<void>((resolve) => {
                        land = () => {
                            read.publishing = now;
                            resolve();
                        };
                    });
                },
            },
        },
    } as unknown as CommandContext;
    return { context, changes, read, events, asked: askedFor, land: () => land() };
}
