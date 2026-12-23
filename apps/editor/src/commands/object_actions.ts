// Delete, Duplicate, the Layers verbs (the Object menu, the action bar, canvas keys and Layers'
// own buttons) and every change Layers writes by the keys it shows (its forms, a drag, Convert to
// Path, a use's inputs or placing one) follow the one rule (pressed.ts): pressed on the objects
// selected, or on the rows Layers showed, each waits for what is in flight and for the reading at
// the session's revision, is planned there on those objects (by their owner, page_objects.ts, for
// a verb) and written at that revision.
import { Refusal, say } from '../messages/say';
import type { PublishingChange, PublishingState } from '../protocol';
import type { ObjectPlanner, Pressed } from '../state/events';
import type { Outcome } from '../state/slices';
import { pressedGraph, seenGraph } from './pressed';
import { change, refused } from './property_commands';
import type { CommandContext } from './registry';

/** The rows Layers chose, pressed on its own buttons, and the graph it showed them on. */
export type PressedRows = { keys: readonly string[]; seen: PublishingState | null };

/** A change Layers writes by the keys it names, read on `seen`. */
export type KeyedChange = { asked: PublishingChange; seen: PublishingState | null };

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
    if (asked.kind === 'use-place') return [asked.pageId];
    return [];
}

/** A change Layers writes by the keys it names. */
export function writeKeyed(context: CommandContext, { asked, seen }: KeyedChange) {
    const { session } = context.services;
    const document = session.current?.document ?? '';
    return change(context, async () => {
        await pressedGraph(context, document, keysOf(asked), seen);
        const live = session.current!;
        await session.changePublishing(asked, live.document, live.revision);
    });
}
