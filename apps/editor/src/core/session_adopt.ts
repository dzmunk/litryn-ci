// Adoption: the session takes a snapshot the worker answered as its current document, carries
// unacknowledged source input across it, and shows its publication (EDITOR_APP "Ownership and
// commit boundary").
import { fault, say } from '../messages/say';
import type { Snapshot } from '../protocol';
import { type Session, disconnect } from './session_state';
import { snapshotRange } from '../source_delta';
import type { SourceAtoms } from './source_atoms';
import { carrySourceTail, nativePatch } from './source_queue';

/** A different document starts with no render owed, nothing typed that waits and no stage
 * timings. */
function forget({ state, deps }: Session) {
    for (const { typed } of state.given) typed.length = 0;
    state.renderSchedule.reset();
    state.wantedRender = false;
    state.unjoined = null;
    state.unanswered = null;
    delete deps.stageTiming.command;
    delete deps.stageTiming.render;
    delete deps.stageTiming.frame;
    delete deps.stageTiming.sourceQueueWaitMs;
}

/** A committed native command's change, applied under the input still queued after it. */
function carry({ state, deps }: Session, previous: Snapshot, next: Snapshot) {
    if (BigInt(next.revision) !== BigInt(previous.revision) + 1n || deps.source.composing)
        throw Error('The source shown changed while a command completed.');
    const patch = nativePatch(previous.projection, next.projection, next.patch);
    const queued = [...state.pending, ...state.following];
    const carried = carrySourceTail(patch, queued);
    const mapped = carried.mapped.map((item, i) => ({
        ...queued[i],
        ...item,
        changes: deps.source.changes(item.set).items,
    }));
    deps.source.applyRemote(carried.visible);
    state.following = mapped.splice(state.pending.length);
    state.pending = mapped;
}

/** The projection shows the snapshot's text when nothing of the person's is unacknowledged. */
function project({ state, deps }: Session, next: Snapshot, switched: boolean, replace: boolean) {
    const { source } = deps;
    if (
        !source.ready ||
        !(
            replace ||
            (!state.pending.length &&
                !state.following.length &&
                !source.composing &&
                source.text() !== next.projection)
        )
    )
        return;
    if (switched) source.reset(next.projection);
    else source.replace(next.projection);
}

/** Its publication installs when it is current and not already shown or on its way. */
function present({ state, deps }: Session, next: Snapshot) {
    const { publication } = deps;
    const again = state.reinstall && !publication.frame.contentWindow?.litrynPreview?.isActive();
    state.reinstall = false;
    if (next.artifact && next.preview === 'current' && !state.pending.length) {
        const url = new URL(next.artifact.url, location.href).href;
        if (
            (again || (publication.installedUrl !== url && publication.frame.src !== url)) &&
            publication.preparedFrame?.dataset.publication !== url &&
            publication.installationUrl !== url
        )
            publication.prepareFrame(url);
    } else publication.retire(deps.input.onPage && next.committed);
}

/** An atom box needs only the spelling of that atom. */
function sourceAtoms(next: Snapshot): SourceAtoms {
    return { atoms: next.atoms, bytes: (from, length) => snapshotRange(next, from, length) };
}

/** The selection a command or history step names, unless the person has moved Source's caret since
 * they gave it, the atoms and the problems, once the source is settled. */
function settle({ state, deps }: Session, next: Snapshot) {
    const { source } = deps;
    const settled =
        source.ready && !state.pending.length && !state.following.length && !source.composing;
    // The first given is the one answered.
    const elsewhere = !!state.given.length && state.given[0]!.moves < state.sourceMoves;
    if (settled && !elsewhere && next.postSelection && next.revision === next.ackRevision)
        source.select(next.postSelection.from, next.postSelection.to);
    if (settled) {
        source.showAtoms(sourceAtoms(next));
        source.showProblems(next.problems || []);
    }
}

export function adopt(s: Session, next: Snapshot, replaceSource = false, acknowledgement = false) {
    const { state, deps } = s;
    const previous = state.current,
        switched = previous?.document !== next.document;
    state.current = next;
    // The request this answers stated the view it had; the page tells again once it is shown.
    state.completion.inView = false;
    deps.checkpoint(next);
    if (switched) forget(s);
    if (
        deps.source.ready &&
        previous &&
        !switched &&
        next.committed &&
        !acknowledgement &&
        previous.revision !== next.revision
    ) {
        try {
            carry(s, previous, next);
        } catch (error) {
            // The source shown and the session's can no longer be joined: the text is kept.
            fault(error);
            state.unjoined ??= previous;
            disconnect(s, say('session.lost-text-kept'));
            return;
        }
    }
    project(s, next, switched, replaceSource);
    present(s, next);
    settle(s, next);
    deps.status();
    deps.source.position();
    queueMicrotask(() => void deps.input.refreshFormats());
}
