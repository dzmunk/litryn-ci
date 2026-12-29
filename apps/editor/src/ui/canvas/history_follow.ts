// Undo or Redo of an object's step selects the object it changed and shows it, once the publication
// of that revision is read (edits/history_object): at once when it already is, else after that
// reading, and never over a choice the person made since (EDITOR_APP "Undo and Redo of an object").
// A change that wrote an object in text selects it likewise: the object whose call starts where the
// session wrote it, read in the publication of exactly that revision; a later revision shown first
// selects nothing (EDITOR_APP "Objects in text").
import type { Registry } from '../../commands/registry';
import { restoredTarget, type Restored } from '../../edits/history_object';
import { groupNamed } from '../../edits/group_choice';
import { objectByKey, type CanvasChoice } from '../../edits/object_change';
import type { PublishingState } from '../../protocol';
import type { Events } from '../../state/events';
import type { TextObject } from '../../state/slices';
import { showRestored, watchChoice } from './show_object';

interface FollowPorts {
    events: Events;
    commands: Registry;
    frame: () => HTMLIFrameElement;
    /** The document shown and its revision, while there is one. */
    current: () => { document: string; revision: string } | null;
    /** The publication read (null while none is), and whether it is of `document` at `revision`. */
    graph: () => PublishingState | null;
    read: (document: string, revision: string) => boolean;
    /** Whether a reading of the publication is under way: it follows once it ends. */
    reading: () => boolean;
    textObjects: () => readonly TextObject[] | null;
    /** The object selected now, kept when the step changed it too. */
    held: () => string;
    select: (object: CanvasChoice) => void;
}

// What waits for its publication: the interval a step restored, or where a written object's call
// starts.
type Following = { document: string; revision: string; choice: ReturnType<typeof watchChoice> } & (
    | { restored: Restored }
    | { written: number }
);

/** Chooses the object `r` names while `wanted`, the person having chosen nothing since: until it is
 * chosen, which in text loads the command's part first, a press or key is theirs. */
async function choose(p: FollowPorts, r: Following, wanted: () => boolean) {
    const graph = p.graph();
    if (!graph || graph.outcome !== 0 || !wanted()) return;
    const inText = (key: string) => p.commands.run('object.select-in-text', { key, wanted });
    const keyOf = (o: TextObject) => `${o.story} ${o.figure}`;
    const objects = p.textObjects();
    if ('written' in r) {
        // The one whose call starts there: none, or two, is no object to choose.
        const at = objects?.filter((o) => o.source[0] === r.written) ?? [];
        if (at.length === 1) await inText(keyOf(at[0]!));
        return;
    }
    const target = restoredTarget(graph, objects, r.restored, p.held());
    const object =
        target?.kind === 'object'
            ? (objectByKey(graph, target.key) ?? groupNamed(graph, target.key))
            : undefined;
    if (object) p.select(object);
    else if (target) await inText(target.key);
    const page = object?.page ?? objects?.find((o) => keyOf(o) === target?.key)?.page;
    if (target && wanted())
        requestAnimationFrame(() => showRestored(p.frame(), target, page ?? null));
}

/** Listens for each object step and each object a change wrote; the function returned follows the
 * last once its publication is read, and is called again whenever a reading ends. */
export function historyFollower(p: FollowPorts) {
    // The one waiting for its publication; the one last taken, which a later one supersedes.
    let waiting: Following | null = null,
        latest: Following | null = null;
    // Shown and read at its document's revision: once that revision has gone, it never will be.
    const read = (at: Following) => {
        const now = p.current();
        return (
            now?.document === at.document &&
            now.revision === at.revision &&
            p.read(at.document, at.revision)
        );
    };
    async function follow() {
        const r = waiting;
        if (!r) return;
        const now = p.current();
        if (now?.document !== r.document || now.revision !== r.revision) {
            r.choice.stop();
            waiting = null;
            return;
        }
        if (p.graph()?.outcome !== 0 || !read(r)) return;
        waiting = null;
        await p.commands.run('object.read-in-text');
        if (read(r)) await choose(p, r, () => latest === r && !r.choice.made);
        r.choice.stop();
    }
    const wait = (what: { restored: Restored } | { written: number }, revision: string) => {
        latest?.choice.stop();
        const view = typeof window === 'undefined' ? null : window;
        const choice = watchChoice([view, p.frame().contentWindow]);
        waiting = latest = { ...what, revision, document: p.current()?.document ?? '', choice };
        if (!p.reading()) void follow();
    };
    p.events.on('history-object', (r) => wait({ restored: r }, r.revision));
    p.events.on('object-written', (w) => wait({ written: w.start }, w.revision));
    return follow;
}
