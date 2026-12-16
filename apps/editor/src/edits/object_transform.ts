// Both Properties and a relative turn or flip address the same object and read its
// effective group. Keep the selection and publication for the command's admission check.
import type { EditorState } from '../state/slices';
import type { SignedInches } from '../protocol';
import { appearanceNode, transformTarget } from './object_change';
import { add, inchesOf, rational } from './geometry';

export function selectedTransform(state: EditorState) {
    const { subject } = state.selection;
    const read = state.model.publishing;
    if (
        subject.kind !== 'object' ||
        !subject.key ||
        subject.decoration !== undefined ||
        !read ||
        read.key.document !== state.session.document ||
        read.graph.outcome !== 0 ||
        read.key.publication !== subject.publication
    )
        return null;
    const index = appearanceNode(read.graph, subject.key);
    if (index === null) return null;
    const target = subject.group ? null : transformTarget(read.graph, index);
    const node = subject.group ? read.graph.nodes[index] : (target?.group ?? target?.node);
    if (!node?.values || (subject.group && node.kind !== 'group')) return null;
    return { subject, at: read.key, graph: read.graph, node, values: node.values };
}

export type Transform = 'left' | 'right' | 'flip-x' | 'flip-y';
type Values = { rotation: SignedInches | null; scale: SignedInches[] | null };

export function transformEdit(values: Values, verb: Transform) {
    if (verb === 'left' || verb === 'right') {
        return rotationEdit(values.rotation, verb === 'left' ? 90 : -90);
    }
    const one = { numerator: '1', denominator: '1', negative: false };
    const axes = values.scale ?? [one, one];
    const axis = verb === 'flip-x' ? 0 : 1;
    return {
        field: 'scale' as const,
        value: axes.map((v, i) => (i === axis ? { ...v, negative: !v.negative } : v)),
    };
}

export function rotationEdit(rotation: Values['rotation'], degrees: number) {
    // Positive angles turn counterclockwise. Preserve the signed spelling within
    // the language's full turn either way. Reduce before checking the exact domain.
    const old = rotation ? rational(rotation) : { n: 0n, d: 1n };
    const angle = add(old, { n: BigInt(degrees), d: 1n });
    const turn = 360n * angle.d;
    if (angle.n > turn) angle.n -= turn;
    if (angle.n < -turn) angle.n += turn;
    return { field: 'rotation' as const, value: inchesOf(angle) };
}
