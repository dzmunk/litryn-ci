// Delete, Duplicate, the Layers verbs (the Object menu, the action bar, canvas keys and Layers'
// own buttons), every change Layers writes by the keys it shows (its forms, a drag, Convert to
// Path, a use's inputs or placing one), Add Page, Delete Page, an object drawn or placed, a
// picture replaced and Problems' Bring onto Page follow the one rule (pressed.ts): pressed on the
// objects selected, the rows Layers showed, the page chosen or the object Problems named, each
// waits for what is in flight and for the reading at the session's revision, is planned there on
// what it names (by their owner, page_objects.ts, for a verb) and written at that revision.
import { offPageKey, ontoPage } from '../edits/on_page';
import { sameSources } from '../core/model_key';
import { Refusal, say } from '../messages/say';
import type { PublishingChange, PublishingState } from '../protocol';
import type { ObjectPlanner, Pressed } from '../state/events';
import type { Outcome } from '../state/slices';
import { type Again, pressedGraph, seenGraph } from './pressed';
import { change, currentGraph, refused } from './property_commands';
import type { CommandContext } from './registry';

/** The rows Layers chose, pressed on its own buttons, and the graph it showed them on. */
export type PressedRows = { keys: readonly string[]; seen: PublishingState | null };

/** A change written by the keys it names, read on `seen`: as asked (`asked`: what Layers writes),
 * or planned by `plan` on the graph at the session's revision, naming `keys` (Add Page and Delete
 * Page, an object drawn or placed, a picture replaced). `document` is the one they were read on,
 * the session's when the change is pressed unless given; `again` says why a key that may now name
 * something else is refused, asking to select the object again unless given. */
export type KeyedChange = {
    seen: PublishingState | null;
    document?: string;
    again?: Again;
} & (
    | { asked: PublishingChange }
    | { keys: readonly string[]; plan: (graph: PublishingState) => PublishingChange }
);

/** Why a command did nothing, or ''. */
export async function whyNot(outcome: Promise<Outcome>) {
    const done = await outcome;
    return done.kind === 'refused' ? done.reason : '';
}

/** What plans `action` (`rows`: on Layers rows), from the objects' owner. */
function plannerOf(context: CommandContext, action: Pressed, rows: boolean) {
    return new Promise<ObjectPlanner | string>((done) => {
        if (!context.events.emit('object-plan', { action, rows, done }))
            done(say('editor.no-document'));
    });
}

/** `action` on the objects selected when it was pressed, or on the Layers rows `given`. */
export async function pressObjects(
    context: CommandContext,
    action: Pressed,
    given?: PressedRows,
): Promise<Outcome> {
    const { subject } = context.state().selection;
    const object = subject.kind === 'object' ? subject : null;
    const keys = given?.keys ?? object?.rows ?? (object?.key ? [object.key] : []);
    if (!given && !keys.length) return refused(say('commands.select-object'));
    const document = context.services.session.current?.document ?? '';
    const seen = given ? given.seen : seenGraph(context, document, object?.publication);
    const planning = plannerOf(context, action, !!given || !!object?.rows);
    return change(context, async () => {
        const planner = await planning;
        if (typeof planner === 'string') throw new Refusal(planner);
        const graph = await pressedGraph(context, document, keys, seen);
        const plan = planner(graph, keys);
        // Nothing to do (Bring Forward on the front object) is no refusal.
        if (typeof plan === 'string') {
            if (plan) throw new Refusal(plan);
            return;
        }
        const { session } = context.services;
        const live = session.current!;
        await session.changePublishing(plan.change, live.document, live.revision);
        plan.after?.();
    });
}

/** The keys `change` names: what it changes, where it puts it, the page it places on. */
function keysOf(asked: PublishingChange) {
    if (asked.kind === 'page-tree')
        return [...asked.ids, asked.target ?? '', asked.before ?? ''].filter(Boolean);
    if (asked.kind === 'use-input') return [asked.use];
    if (asked.kind === 'use-place' || asked.kind === 'page-create') return [asked.pageId];
    return [];
}

/** A change by the keys it names, as asked or planned at the session's revision. */
export function writeKeyed(context: CommandContext, keyed: KeyedChange) {
    const { session } = context.services;
    const document = keyed.document ?? session.current?.document ?? '';
    const keys = 'asked' in keyed ? keysOf(keyed.asked) : keyed.keys;
    return change(context, async () => {
        const graph = await pressedGraph(context, document, keys, keyed.seen, keyed.again);
        const asked = 'asked' in keyed ? keyed.asked : keyed.plan(graph);
        const live = session.current!;
        await session.changePublishing(asked, live.document, live.revision);
    });
}

/** Bring onto Page (edits/on_page.ts): the page's own object whose call starts at `from` in the
 * source Problems was showing, named by its key on the reading of that revision, moved back onto
 * its page on the reading at the session's revision. */
export function bringOntoPage(context: CommandContext, from: number) {
    const { session } = context.services;
    const read = context.state().model.publishing;
    const live = session.current;
    const revision = live?.revision;
    if (read && live && sameSources(read.key, live)) {
        const key = offPageKey(read.graph, from);
        if (!key) return Promise.resolve(refused(say('canvas.onto-page-unknown')));
        const plan = (graph: PublishingState) => ontoPage(graph, key);
        return writeKeyed(context, { seen: read.graph, keys: [key], plan });
    }
    // Not read at that revision: named on the reading of it, once the work in flight has landed.
    const document = live?.document ?? '';
    return change(context, async () => {
        const graph = await currentGraph(context, document);
        const now = session.current!;
        // Problems found in an older source name nothing here: the list shows them anew.
        if (now.revision !== revision) return;
        const key = offPageKey(graph, from);
        if (!key) throw new Refusal(say('canvas.onto-page-unknown'));
        await session.changePublishing(ontoPage(graph, key), now.document, now.revision);
    });
}
