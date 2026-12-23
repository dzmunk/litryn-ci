// The one rule for a change the person made to an object: a Properties field, an Object menu verb,
// Delete, Duplicate, a Layers action. It waits for what is in flight and for the reading at the
// session's revision, then is planned there by the keys the field or menu showed and written on
// those objects, whatever was read or chosen meanwhile. It is refused only where a key may no
// longer name the object it named when pressed.
import { refusal } from '../messages/say';
import { ordinalKey, ordinalShape, treeShape } from '../edits/geometry';
import type { PublishingState } from '../protocol';
import { currentGraph } from './property_commands';
import type { CommandContext } from './registry';

/** The graph read for `document` when a field or menu was pressed, if one was: with
 * `publication`, the one the object pressed on was chosen on. */
export function seenGraph(context: CommandContext, document: string, publication?: string) {
    const read = context.state().model.publishing;
    return read?.key.document === document &&
        read.graph.outcome === 0 &&
        (publication === undefined || read.key.publication === publication)
        ? read.graph
        : null;
}

/** Whether `key`, read on `seen` when it was pressed, may name another object on `now`. An id never
 * does. A tree key (`#N`) or an ordinal name (`@frameN`) holds only while its tree keeps its
 * shape, and nothing proves it without the graph it was read on. */
function renamed(seen: PublishingState | null, now: PublishingState, key: string) {
    if (key.startsWith('#')) return !seen || treeShape(seen) !== treeShape(now);
    return ordinalKey(key) && (!seen || ordinalShape(seen) !== ordinalShape(now));
}

/** The graph a change pressed on `keys` (read on `seen`) is planned on: the one at the session's
 * revision once what is in flight has landed. A key that may now name another object is refused,
 * so the person selects it again; nothing is planned on a guess. */
export async function pressedGraph(
    context: CommandContext,
    document: string,
    keys: readonly string[],
    seen: PublishingState | null,
) {
    const graph = await currentGraph(context, document);
    if (keys.some((key) => renamed(seen, graph, key))) throw refusal('canvas.select-again');
    return graph;
}
