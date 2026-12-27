// Delete, Duplicate and the Layers verbs plan here, on the graph their command read at the
// session's revision (object_actions.ts) and on the objects pressed: one object by its key, rows
// of Layers by the panel, which knows what this workspace hides and locks. Isolate is Layers' own
// view, on the rows the selection has.
import { duplicateObject } from '../edits/duplicate_object';
import { deletedKey } from '../edits/geometry';
import { objectByKey } from '../edits/object_change';
import { say, shown } from '../messages/say';
import type { PublishingState } from '../protocol';
import type { Events, LayersVerb, ObjectPlan, Pressed } from '../state/events';
import type { Subject } from '../state/slices';

interface PageObjects {
    subject(): Subject;
    /** Whether this workspace hides or locks the object `key`. */
    blocked(key: string): boolean;
    clear(): void;
    layers(): Promise<{
        plan(action: LayersVerb, keys: readonly string[], graph: PublishingState): ObjectPlan;
        perform(action: 'isolate', keys: readonly string[]): Promise<string>;
    }>;
}

/** Once `keys` are deleted, a selection of them is cleared. */
function cleared(ports: PageObjects, keys: readonly string[]) {
    const now = ports.subject();
    const held = now.kind === 'object' ? (now.rows ?? [now.key]) : [];
    if (held.length === keys.length && held.every((key, i) => key === keys[i])) ports.clear();
}

/** Delete or Duplicate of the one object `key` names in `graph`. */
function objectPlan(
    ports: PageObjects,
    action: 'delete' | 'duplicate',
    key: string,
    graph: PublishingState,
): ObjectPlan {
    const object = objectByKey(graph, key);
    if (!object) return say('canvas.object-gone');
    if (ports.blocked(key)) return say('publishing.choose-object');
    const change =
        action === 'duplicate'
            ? duplicateObject(graph, object)
            : { kind: 'page-tree' as const, action, ids: [deletedKey(graph, object)] };
    if (typeof change === 'string') return change;
    return { change, after: () => action === 'delete' && cleared(ports, [key]) };
}

async function planner(ports: PageObjects, action: Pressed, rows: boolean) {
    if (action === 'duplicate' || (action === 'delete' && !rows))
        return (graph: PublishingState, keys: readonly string[]) =>
            keys.length === 1
                ? objectPlan(ports, action, keys[0]!, graph)
                : say('publishing.choose-object');
    const layers = await ports.layers();
    return (graph: PublishingState, keys: readonly string[]): ObjectPlan => {
        const plan = layers.plan(action, keys, graph);
        if (typeof plan === 'string' || action !== 'delete') return plan;
        return { ...plan, after: () => (plan.after?.(), cleared(ports, keys)) };
    };
}

export function listenToPageObjects(events: Events, ports: PageObjects) {
    events.on(
        'object-plan',
        ({ action, rows, done }) =>
            void planner(ports, action, rows).then(done, (error) => done(shown(error))),
    );
    events.on('object-action', ({ done }) => {
        const subject = ports.subject();
        const keys = subject.kind === 'object' ? (subject.rows ?? [subject.key]) : [];
        void ports
            .layers()
            .then((layers) => layers.perform('isolate', keys))
            .then(done, (error) => done(shown(error)));
    });
}
