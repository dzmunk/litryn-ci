// The commands that change the text selected through the session (commands/text_place.ts
// `changeSelected`), run over a range of Source: what they ask, send and say.
import type { CommandContext } from '../commands/registry';
import { type AskTable, type AskValue, createEvents } from '../state/events';

export const SELECTED = { visual: false, target: Array<string>(10).fill('0'), from: 6, to: 11 };

interface Given {
    /** Source's text, in which `SELECTED` is selected. */
    text?: string;
    /** What the paragraph's reading says. */
    reading?: object;
    /** The session's answer to a change, or what it throws. */
    answer?(change: unknown): object;
}

/** Revision 7 of document 1, whose answers land at once. */
export function selectedInSource({ text = 'One words.', reading = {}, answer }: Given = {}) {
    const asked: AskValue[] = [],
        sizes: AskTable[] = [],
        sent: unknown[] = [],
        said: string[] = [];
    const events = createEvents();
    events.on('ask-value', (ask) => {
        if ('columns' in ask) sizes.push(ask);
        else asked.push(ask);
    });
    const session = {
        current: { document: '1', revision: '7' },
        pending: [],
        waitSlot: async () => {},
        async changePublishing(change: unknown) {
            sent.push(change);
            return { status: 0, committed: true, revision: '8', ...answer?.(change) };
        },
    };
    const context = {
        services: {
            input: {
                continuation: { active: false, pending: 0 },
                selectionCommand: () => SELECTED,
                inTurn: (run: () => Promise<unknown>) => run(),
            },
            session,
            onPage: () => false,
            source: { ready: true, text: () => text, selection: () => SELECTED },
            queries: { paragraph: async () => {}, paragraphHeld: () => reading },
        },
        events,
        notify: (words: string) => void said.push(words),
    } as unknown as CommandContext;
    return { context, asked, sizes, sent, said };
}
