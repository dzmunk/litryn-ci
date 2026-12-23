// The paragraph commands' unit-test fixture: a live session that records each change it is
// asked to make, and a context whose page holds a caret.
import { paragraphSpecs } from '../commands/paragraph_commands';
import type { CommandContext } from '../commands/registry';

export const run = (id: string, context: CommandContext, arg?: unknown) =>
    paragraphSpecs.find((spec) => spec.id === id)!.run!(context, arg);

const settings = {
    paragraphs: 1,
    outcome: 0,
    wordSpacing: { min: '75%', desired: '100%', max: '150%' },
    glyphScaling: { min: '99%', desired: '100%', max: '101%' },
    letterSpacing: { min: '-0.4%', desired: '0%', max: '0.8%' },
};

type Recorded = { change: unknown; document: string; revision: string };

/** A live session at revision 4 of document 1, recording each change it is asked to make. */
function recording(changes: Recorded[]) {
    return {
        current: { document: '1', revision: '4' },
        pending: [],
        busy: false,
        wantedRender: false,
        renderSchedule: { pending: false },
        disconnected: false,
        waitSlot: async () => {},
        ahead: (run: () => unknown) => run(),
        sourceBarrier: async () => {},
        changePublishing: async (change: unknown, document: string, revision: string) => {
            changes.push({ change, document, revision });
        },
    };
}

/** A context whose page holds a caret in `target`, recording each change. */
export function setup(
    options: {
        onPage?: boolean;
        paragraphs?: number;
        target?: string[];
        mapped?: string[];
        style?: number;
    } = {},
) {
    const changes: Recorded[] = [];
    const flags = { composing: false, continuation: false };
    const session = recording(changes);
    // The caret's reading, wherever a test moves it.
    const held = { revision: '4', target: options.target ?? ['t'], publication: '' };
    const state = {
        ...settings,
        paragraphs: options.paragraphs ?? 1,
        style: options.style ?? 0,
        styleMixed: false,
    };
    const context = {
        services: {
            session,
            queries: {
                paragraph: async () => state,
                // Source's caret maps to the page's target the reading names.
                paragraphHeld: () => {
                    const place = (options.onPage ?? true) ? held.target : (options.mapped ?? null);
                    return { ...held, state, place };
                },
            },
            input: {
                get continuation() {
                    return { active: flags.continuation };
                },
                interrupt() {},
                selectionCommand: () =>
                    (options.onPage ?? true)
                        ? { visual: true, target: held.target, from: 0, to: 0 }
                        : { visual: false, target: [], from: 12, to: 12 },
            },
            source: {
                get composing() {
                    return flags.composing;
                },
            },
            publication: { frame: { contentWindow: null }, upToDate: () => true },
            onPage: () => options.onPage ?? true,
        },
        // The document declares one shared value, `gutter`.
        state: () => ({
            model: {
                publishing: { key: { document: '1' }, graph: { values: [{ id: 'gutter' }] } },
                paragraph: null,
            },
        }),
    } as unknown as CommandContext;
    return { context, changes, flags, session, held };
}
