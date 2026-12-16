// A block standing apart that a key beside it chose as an object, without text stops.
// Only the session's exact object reading can turn the returned source span into a selection.
import { inTextSubject, textObjectKey } from './text_objects_reading';
import { type VisualInput, interrupt } from './visual_input_state';
import { say } from '../messages/say';

export function dropBlock(v: VisualInput) {
    const { block } = v.state;
    v.state.block = null;
    if (block?.selected && v.deps.inText.key() === textObjectKey(block.selected))
        v.deps.inText.choose(null);
}

export async function chooseBlock(v: VisualInput) {
    const { state, deps } = v;
    const { block, continuation } = state;
    if (!block || block.selected) return;
    try {
        await deps.inText.read();
        if (state.block !== block || !continuation.open) return;
        const live = deps.session.current;
        const matches = deps.inText
            .objects()
            ?.filter((o) => o.source[0] === block.from && o.source[1] === block.to);
        if (
            matches?.length === 1 &&
            live?.document === continuation.document &&
            live.revision === continuation.revision &&
            live.artifact?.publication === block.publication &&
            deps.publication.upToDate()
        ) {
            block.selected = matches[0]!;
            deps.inText.choose(inTextSubject(block.selected, block.publication));
            state.again = true;
            return;
        }
    } catch {
        if (state.block !== block) return;
    }
    state.block = null;
    interrupt(v, 'no-deletion');
    deps.message(say('editor.still-updating'));
}

/** Take only the block that still has the keyboard selection. A stale choice never falls
 * through to a deletion at the old text caret. */
export function takeBlock(v: VisualInput) {
    const { block } = v.state;
    const selected = block?.selected;
    const chosen = selected && v.deps.inText.key() === textObjectKey(selected);
    dropBlock(v);
    const live = v.deps.session.current;
    if (
        !block ||
        !chosen ||
        live?.document !== block.document ||
        live.revision !== block.revision ||
        live.artifact?.publication !== block.publication ||
        !v.deps.publication.upToDate()
    )
        return Promise.resolve(null);
    return v.deps.session.command('text-object-delete', {
        story: selected.story,
        figure: selected.figure,
        publication: block.publication,
        taking: true,
    });
}
