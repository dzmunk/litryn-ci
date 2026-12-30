// A command acts at the revision typed input lands on: it waits for that input, never refuses
// because of it (EDITOR_APP "Typing and Undo"). The wait ends when the page shows the current
// revision, or says why it cannot.
import { outdated } from '../messages/outdated';
import { say, shown } from '../messages/say';
import type { CommandServices } from './services';

/** How often the wait looks again, and how long it waits at most, in milliseconds. */
const LOOK = 25;
const LONGEST = 30000;

const pause = (ms: number) => new Promise<void>((resolve) => setTimeout(resolve, ms));

/** What a command waits for: typed input landed (`input`), the session's queue answered too
 * (`queue`), the revision it all landed on laid out (`laid`), the page showing it (`page`), and
 * every page of it exact (`whole`), for what reads or goes to any page (PUBLISHING "Pending
 * pages"). */
type Wait = 'input' | 'queue' | 'laid' | 'page' | 'whole';

/** Whether what `wait` names has landed. What was typed on the page has once it is all sent: the
 * pages it brings are not waited for. */
function landed({ session, input, source }: CommandServices, wait: Wait) {
    const { continuation } = input;
    if ((continuation.active && continuation.pending > 0) || source.composing) return false;
    if (wait === 'input') return true;
    if (session.busy || session.pending.length) return false;
    // An acknowledged source edit can still be waiting for the coalescing timer to make its
    // render eligible. Its stale page is temporary during that interval.
    return wait === 'queue' || (!session.wantedRender && !session.renderSchedule.pending);
}

/** Waits for what `wait` names. Null once it has landed, else why it cannot (a plain
 * sentence). */
export async function settle(services: CommandServices, wait: Wait): Promise<string | null> {
    const until = performance.now() + LONGEST;
    for (;;) {
        if (wait !== 'input') await services.session.waitSlot();
        const { session, publication } = services;
        if (wait !== 'input') {
            if (session.disconnected) return say('editor.connection-lost');
            if (!session.current) return say('editor.no-document');
        }
        if (landed(services, wait)) {
            if (wait === 'input' || wait === 'queue') return null;
            if (wait === 'whole' && publication.upToDate()) {
                try {
                    await session.completePages();
                    return null;
                } catch (error) {
                    return shown(error);
                }
            }
            if (wait === 'page' && publication.upToDate()) return null;
            if (session.current!.preview !== 'current') return say(outdated(session.current!));
            if (wait === 'laid') return null;
        }
        if (performance.now() > until) return say('editor.still-updating');
        await pause(LOOK);
    }
}
