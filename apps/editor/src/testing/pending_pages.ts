// A preview with a page still waiting for its exact placement. The test
// releases its pending work, then observes the order of moves and edits.
import type { Pages } from '../core/session_completion';
import type { CaretMove } from '../core/visual_continuation';
import { continueVisual } from '../core/visual_continue';
import { createVisualInputState } from '../core/visual_input_state';
import { awaitPages } from '../core/visual_pending';

/** What a deletion takes, named by whether it is by word. */
const deletionSelection = (_: string, forward: boolean, _count: number, word = false) => ({
    target: [word ? 'word' : 'deleted'],
    action: forward ? 3 : 2,
    consumed: 1,
});

/** Work the session answers: `end` ends it, letting every wait for it go on. */
function work() {
    const waits: (() => void)[] = [];
    const w = {
        idle: false,
        ended: () => (w.idle ? Promise.resolve() : new Promise<void>((r) => waits.push(r))),
        async end() {
            w.idle = true;
            waits.splice(0).forEach((resolve) => resolve());
            await new Promise((resolve) => setTimeout(resolve, 0));
        },
    };
    return w;
}

/** The page shown: a caret move waits for its page (page 1, or the one it names) while pages are
 * pending, else is logged. */
function pagePreview(
    page: { pending: boolean; revision: number },
    log: string[],
    input: () => ReturnType<typeof createVisualInputState>,
) {
    return {
        publication: 'p',
        isActive: () => true,
        get identity() {
            return { revision: String(page.revision) };
        },
        selectionState: () => ({ nativeSelection: { collapsed: true } }),
        commandSelection: () => ['target'],
        pendingPages: () => (page.pending ? { exact: 1, pages: 2 } : null),
        moveCaret: (_: string, move: CaretMove) => {
            if (page.pending) awaitPages(input(), 'move', { ...move, ask: move.ask ?? [1, 2] });
            else log.push(move.key);
            return true;
        },
        deletionWaits: () => (page.pending ? 1 : null),
        deletionSelection,
        focusInput: () => true,
    };
}

export function pendingPages(answer?: () => Promise<unknown>) {
    const log: string[] = [],
        messages: string[] = [];
    const w = work();
    let draws = 0;
    // `stuck`: the page asked for comes, still pending.
    const page = { pending: true, revision: 1, stuck: false };
    const asked: string[] = [];
    const shown = { document: 'd' };
    const preview = pagePreview(page, log, () => v);
    const v = createVisualInputState({
        onPage: () => true,
        takePage() {},
        session: {
            get current() {
                return {
                    document: shown.document,
                    revision: String(page.revision),
                    preview: 'current',
                };
            },
            get busy() {
                return !w.idle;
            },
            querying: false,
            pending: [],
            giving: false,
            note() {},
            answered() {},
            give: (run: () => unknown, turn: (start: () => unknown) => unknown) => turn(run),
            typingRuns: 2,
            settled: w.ended,
            waitSlot: async () => {},
            async askPage([first, end]: Pages) {
                asked.push(`pages ${first} to ${end - 1}`);
                await w.ended();
                page.pending = page.stuck;
            },
            async command(_: string, sent: { text: string; action: number; target: string[] }) {
                if (answer) return answer();
                log.push(sent.action ? `delete ${sent.target[0]}` : sent.text);
                page.revision++;
                setTimeout(() => void continueVisual(v), 0); // Its page adopted.
                return { status: 0, committed: true, revision: String(page.revision) };
            },
        },
        publication: {
            frame: { contentWindow: { litrynPreview: preview } },
            adoptingFrame: false,
            upToDate: () => w.idle,
        },
        source: { composing: false },
        message: (text: string) => void messages.push(text),
        status: () => void ++draws,
    } as never);
    return { v, log, messages, end: w.end, drawn: () => draws, page, asked, shown, preview };
}
