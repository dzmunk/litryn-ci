// What Delete or a Layers verb changes in the page tree: planned on the graph read at the
// session's revision, for the rows it was pressed on (commands/object_actions.ts).
import { deletedKey } from '../../edits/geometry';
import { stepTarget } from '../../edits/layer_order';
import { say } from '../../messages/say';
import type { PublishingChange, PublishingState } from '../../protocol';
import type { LayersVerb } from '../../state/events';
import { type Grouping, grouping } from './group_follow';

type Layer = PublishingState['layers'][number];

/** A tree node's key: its id, else its place in the tree (`#N`), which holds for one tree shape. */
export const nodeKey = (graph: PublishingState, node: number) => graph.nodes[node].id || `#${node}`;

/** The change `action` makes on the rows `rows`, of which `own` stand for authored tree nodes,
 * with the group a Group makes; '' when there is nothing to do (Bring Forward on the front
 * object), or why it cannot. */
export function layerChange(
    graph: PublishingState,
    action: LayersVerb,
    rows: readonly Layer[],
    own: readonly Layer[],
): { change: PublishingChange; wanted: Grouping | null } | string {
    const many = action === 'delete' || action === 'group';
    if (
        many
            ? !own.length || (action === 'delete' && own.length < rows.length)
            : own.length !== 1 || rows.length !== 1
    )
        return say(many ? 'layers.select-own' : 'layers.select-one');
    // A picture a group holds alone goes with its group.
    const ids = own.map((row) =>
        action === 'delete' && row.kind === 'image' && row.object !== null
            ? deletedKey(graph, graph.images[row.object]!)
            : nodeKey(graph, row.node!),
    );
    const step = action === 'forward' || action === 'backward';
    const move = step ? stepTarget(graph, own[0]!.node!, action === 'forward') : {};
    if (!move) return '';
    const wanted =
        action === 'group'
            ? grouping(
                  graph,
                  own.map((row) => row.node!),
              )
            : null;
    return { change: { kind: 'page-tree', action: step ? 'move' : action, ids, ...move }, wanted };
}
