// What the person reads when the session refuses a change by name (the wire's treeRefusal,
// fit outcome or editRefusal): each name's catalogue key, and the refusal it throws or shows.
import { type MessageKey, type Refusal, refusal, say } from '../messages/say';

const TREE = {
    unknown: 'refusals.tree-unknown',
    derived: 'refusals.tree-derived',
    'not-group': 'refusals.tree-not-group',
    'cross-owner': 'refusals.tree-cross-owner',
    cycle: 'refusals.tree-cycle',
    'not-siblings': 'refusals.tree-not-siblings',
    noncontiguous: 'refusals.tree-noncontiguous',
    ancestor: 'refusals.tree-ancestor',
    duplicate: 'refusals.tree-duplicate',
    depth: 'refusals.tree-depth',
    referenced: 'refusals.tree-referenced',
    'name-invalid': 'refusals.tree-name-invalid',
    'name-taken': 'refusals.tree-name-taken',
    comment: 'refusals.tree-comment',
    geometry: 'refusals.tree-geometry',
    empty: 'refusals.tree-empty',
    stale: 'editor.changed-meanwhile',
    effect: 'refusals.tree-effect',
    relationship: 'refusals.tree-relationship',
    'value-invalid': 'refusals.tree-value-invalid',
    coordinates: 'refusals.tree-coordinates',
    'not-shared': 'refusals.tree-not-shared',
    'no-fit': 'refusals.tree-no-fit',
    included: 'refusals.tree-included',
    'not-copyable': 'refusals.tree-not-copyable',
    'decoration-order': 'refusals.tree-decoration-order',
    layered: 'refusals.tree-layered',
    spread: 'refusals.tree-spread',
} as const satisfies Record<string, MessageKey>;

const FIT = {
    'no-frame': 'refusals.fit-no-frame',
    generated: 'refusals.fit-generated',
    'no-text': 'refusals.fit-no-text',
    'no-room': 'refusals.fit-no-room',
    'page-bound': 'refusals.fit-page-bound',
    'page-ceiling': 'refusals.fit-page-ceiling',
    composition: 'refusals.fit-composition',
    unauthorized: 'refusals.fit-unauthorized',
    source: 'refusals.fit-source',
    work: 'refusals.fit-work',
    stale: 'refusals.fit-stale',
} as const satisfies Record<string, MessageKey>;

const EDIT = {
    'cell-boundary': 'refusals.edit-cell-boundary',
    structure: 'refusals.edit-structure',
    spacing: 'refusals.edit-spacing',
    empty: 'refusals.edit-empty',
    selection: 'refusals.edit-selection',
    profile: 'refusals.edit-profile',
    source: 'refusals.edit-source',
} as const satisfies Record<string, MessageKey>;

const keyOf = <T extends Record<string, MessageKey>>(
    table: T,
    name: string,
    otherwise: MessageKey,
): MessageKey => (Object.hasOwn(table, name) ? table[name as keyof T] : otherwise) as MessageKey;

// Every key here takes no placeholder.
const refused = (key: MessageKey) => refusal(key as 'refusals.tree');

/** A page tree action the session refused, by its reason. */
export function treeRefusal(reason: string): Refusal {
    return refused(keyOf(TREE, reason, 'refusals.tree'));
}

/** Fit or Extend to fit, refused with the session's outcome. */
export function fitRefusal(outcome: string): Refusal {
    return refused(keyOf(FIT, outcome, 'refusals.fit'));
}

/** A typed edit on the page the session refused, by its reason. */
export function editRefusal(reason: string): string {
    return say(keyOf(EDIT, reason, 'refusals.edit') as 'refusals.edit');
}
