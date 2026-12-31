// Undo and Redo of an object's step (EDITOR_APP "Undo and Redo of an object"): the session says
// the step changed an object and gives the source interval it restored; the object is the one whose
// source holds that interval, found by its owner in the publication read after the step, never by
// where anything was painted. A group on a page is such an object, as a press there chooses it
// (group_choice.ts). The canvas and Layers then select it and show it.
import type { PublishingState } from '../protocol';
import type { TextObject } from '../state/slices';
import { objectKey } from './geometry';
import { groupNamed } from './group_choice';

/** The interval Undo or Redo restored, in the source of `revision`. */
export interface Restored {
    from: number;
    to: number;
    revision: string;
}
/** The object to select: one on a page by its owner key, or one written in text by `story figure`. */
export type RestoredTarget = { kind: 'object' | 'in-text'; key: string };

type Candidate = RestoredTarget & { start: number; end: number };

const holds = (c: Candidate, r: Restored) => c.start <= r.from && r.to <= c.end;
const inside = (c: Candidate, r: Restored) => r.from <= c.start && c.end <= r.to;

// Each object of the publication with its source: the page tree's frames, drawn shapes, images and
// groups by their nodes, and the objects written in text.
function candidates(graph: PublishingState, objects: readonly TextObject[] | null): Candidate[] {
    const all: Candidate[] = [];
    const groups = (graph.nodes ?? []).flatMap((node, at) => {
        const group = node.kind === 'group' ? groupNamed(graph, `#${at}`) : undefined;
        return group ? [group] : [];
    });
    for (const object of [...graph.frames, ...graph.graphics, ...graph.images, ...groups]) {
        const node = object.node === null ? undefined : graph.nodes[object.node];
        if (node)
            all.push({
                kind: 'object',
                key: objectKey(object),
                start: node.reveal.start,
                end: node.reveal.start + node.reveal.length,
            });
    }
    for (const o of objects ?? [])
        all.push({
            kind: 'in-text',
            key: `${o.story} ${o.figure}`,
            start: o.source[0],
            end: o.source[1],
        });
    return all;
}

/** The object Undo or Redo of an object's step changed: the smallest whose source holds the
 * restored interval (an option written or a call moved within it), else, for a step that moved
 * objects past each other (an arrangement), the one selected (`held`, an owner key) when its
 * source lies inside the interval, else the first that does. Null when none does: a step that
 * removed the object leaves nothing to select. */
export function restoredTarget(
    graph: PublishingState,
    objects: readonly TextObject[] | null,
    restored: Restored,
    held: string,
): RestoredTarget | null {
    const all = candidates(graph, objects);
    const holding = all
        .filter((c) => holds(c, restored))
        .sort((a, c) => a.end - a.start - (c.end - c.start))[0];
    const within = all.filter((c) => inside(c, restored)).sort((a, c) => a.start - c.start);
    const chosen = holding ?? within.find((c) => c.key === held) ?? within[0];
    return chosen ? { kind: chosen.kind, key: chosen.key } : null;
}
