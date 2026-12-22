// Undo or Redo of an object's step selects the object it changed and shows it, once the publication
// of that revision is read (edits/history_object): at once when it already is, else after that
// reading, and never over a choice the person made since (EDITOR_APP "Undo and Redo of an object").
import type { Registry } from '../../commands/registry';
import { restoredTarget, type Restored } from '../../edits/history_object';
import { objectByKey, type CanvasObject } from '../../edits/object_change';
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
    select: (object: CanvasObject) => void;
}

type Following = Restored & { document: string; choice: ReturnType<typeof watchChoice> };

/** Listens for each object step; the function returned follows the last once its publication is
 * read, and is called again whenever a reading ends. */
export function historyFollower(p: FollowPorts) {
    // The step waiting for its publication; the one last taken, which a later step supersedes.
    let restored: Following | null = null,
        latest: Following | null = null;
    const read = (at: Following) =>
        p.current()?.document === at.document && p.read(at.document, at.revision);
    async function follow() {
        const r = restored;
        const now = p.current();
        if (r && (now?.document !== r.document || now.revision !== r.revision)) {
            r.choice.stop();
            restored = null;
        }
        if (!r || p.graph()?.outcome !== 0 || !read(r)) return;
        restored = null;
        await p.commands.run('object.read-in-text');
        r.choice.stop();
        const graph = p.graph();
        if (latest !== r || !graph || graph.outcome !== 0 || !read(r) || r.choice.made) return;
        const objects = p.textObjects();
        const target = restoredTarget(graph, objects, r, p.held());
        const object = target?.kind === 'object' ? objectByKey(graph, target.key) : undefined;
        if (object) p.select(object);
        else if (target) await p.commands.run('object.select-in-text', target.key);
        const page =
            object?.page ?? objects?.find((o) => `${o.story} ${o.figure}` === target?.key)?.page;
        if (target) requestAnimationFrame(() => showRestored(p.frame(), target, page ?? null));
    }
    p.events.on('history-object', (r) => {
        latest?.choice.stop();
        const view = typeof window === 'undefined' ? null : window;
        const choice = watchChoice([view, p.frame().contentWindow]);
        restored = latest = { ...r, document: p.current()?.document ?? '', choice };
        if (!p.reading()) void follow();
    });
    return follow;
}
