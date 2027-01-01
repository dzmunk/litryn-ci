// The session's publication work: proof export of the current complete publication, a typed
// publication change as one native command, and the story the preview shows.
import { outdated } from '../messages/outdated';
import { Refusal, refusal, say } from '../messages/say';
import type { ProofRequest, PublishingChange } from '../protocol';
import type { Proofed } from '../replies';
import { command } from './session_command';
import { answered, noted } from './session_given';
import { adopt } from './session_adopt';
import { pump, sourceBarrier } from './session_queue';
import { finishQuery } from './session_slot';
import { problemText } from './session_queries';
import { editRefusal, fitRefusal, refusedValue, treeRefusal } from './session_refusals';
import { type Session, inputPending, phase, sectioned } from './session_state';

function validProof(request: ProofRequest) {
    const { kind } = request,
        page = kind === 'svg' ? request.page : undefined,
        reflowable = kind === 'epub' || kind === 'html',
        time = kind === 'pdfx' || reflowable ? request.time : undefined,
        title = reflowable ? new TextEncoder().encode(request.title) : undefined;
    return !(
        !['preflight', 'pdf', 'svg', 'pdfx', 'epub', 'html'].includes(kind) ||
        (kind === 'svg' && (!Number.isInteger(page) || page! < 0 || page! >= 32)) ||
        ((kind === 'pdfx' || reflowable) && (!Number.isSafeInteger(time) || time! < 0)) ||
        (reflowable && (!title!.length || title!.length > 255 || title!.includes(0))) ||
        (kind !== 'preflight' && request.problems !== undefined && request.problems !== true)
    );
}

/** The proof's answer, checked to belong to the publication it was asked of. */
function checkProof(
    s: Session,
    request: ProofRequest,
    result: Proofed,
    asked: { document: string; revision: string; matches: () => boolean },
) {
    const { document, revision, matches } = asked;
    if (
        !matches() ||
        s.state.pending.length ||
        result.document !== document ||
        result.revision !== revision
    )
        throw refusal('editor.changed-meanwhile');
    const { kind } = request;
    if (
        result.status ||
        (kind === 'preflight' ? !result.preflight : !result.proof && !result.proofRefusal?.length)
    )
        throw refusal('session.export-refused');
}

export async function queryProof(
    s: Session,
    request: ProofRequest,
    document: string,
    revision: string,
    publication: string,
): Promise<Proofed> {
    const { state, deps } = s;
    const matches = () =>
        state.current?.document === document &&
        state.current.revision === revision &&
        state.current.authorized &&
        state.current.compositionView === 'Publication' &&
        !state.current.selectedStory &&
        state.current.artifact?.publication === publication &&
        deps.publication.upToDate() &&
        !inputPending(s);
    if (phase(s) !== 'idle' || !matches()) throw refusal('editor.still-updating');
    if (!validProof(request)) throw Error('Invalid proof request.');
    const { kind } = request;
    state.querying = true;
    deps.status();
    try {
        const result = await deps.ask(kind === 'preflight' ? 'preflight' : 'proof-export', {
            document,
            revision,
            publication,
            ...(kind === 'preflight' ? {} : { format: kind }),
            ...(kind === 'svg' ? { proofPage: request.page } : {}),
            ...(kind === 'pdfx' ? { time: request.time } : {}),
            ...(kind === 'epub' || kind === 'html'
                ? { time: request.time, title: request.title }
                : {}),
            ...(kind !== 'preflight' && request.problems ? { problems: true } : {}),
        });
        checkProof(s, request, result, { document, revision, matches });
        if (result.proofPublication !== publication) throw refusal('editor.changed-meanwhile');
        return result;
    } finally {
        finishQuery(s);
    }
}

/** The session's refusal of a change that names no reason: the field that asked may say what it
 * takes instead. */
export class ChangeRefused extends Refusal {}

/** Why input still holds the document: a character being composed, or typing still landing. */
const holding = (s: Session) =>
    refusal(s.deps.source.composing ? 'editor.composing' : 'editor.still-updating');

/** A change of the document as one native command: its answer, or its refusal thrown. */
export async function changePublishing(
    s: Session,
    intention: PublishingChange,
    document: string,
    revision: string,
) {
    const { state, deps } = s;
    const sourceFormat = deps.declarations();
    if (inputPending(s)) throw holding(s);
    // From here until it is answered the change is on its way, though it may wait its turn behind
    // a reading: the status says the pages are updating, and the canvas holds a press for the
    // page that paints the change (EDITOR_APP "No blink while a change lands").
    const given = noted(s);
    state.changing++;
    deps.status();
    try {
        await sourceBarrier(s);
        const { current } = state;
        if (
            !current ||
            current.document !== document ||
            current.revision !== revision ||
            inputPending(s)
        )
            throw refusal('editor.changed-meanwhile');
        const { kind, ...payload } = intention;
        const next = await command(
            s,
            kind,
            // Declarations a change writes take the editor's format; the host asks it of each.
            { ...payload, sourceFormat },
            given,
            'caller',
        );
        if (kind === 'frame-fit' && next?.status && next.fit) throw fitRefusal(next.fit.outcome);
        if (next?.status && next.treeRefusal) throw treeRefusal(next.treeRefusal, intention);
        // The problem a change would have made says more than that its place takes none of it.
        if (next?.status && next.refusalProblem)
            throw refusedValue(intention, (await problemText(next.refusalProblem))!);
        if (next?.status && next.editRefusal) throw editRefusal(next.editRefusal);
        if (!next || next.status) throw new ChangeRefused(say('session.change-refused'));
        return next;
    } finally {
        state.changing--;
        answered(s, given);
        deps.status();
    }
}

/** The render of one story, or of the whole publication (`story` null). */
async function renderStory(s: Session, story: string | null, document: string, revision: string) {
    const { state, deps } = s;
    const next = await deps.post('render', { document, revision, story, sections: sectioned(s) });
    if (
        state.current!.document !== document ||
        state.current!.revision !== revision ||
        next.document !== document ||
        next.revision !== revision
    )
        throw Error('Story response belongs to a different source.');
    adopt(s, next);
    if (next.status || next.preview !== 'current') throw refusal(outdated(next));
}

export async function selectStory(
    s: Session,
    story: string | null,
    document: string,
    revision: string,
) {
    const { state, deps } = s;
    if (inputPending(s)) throw holding(s);
    await sourceBarrier(s);
    if (
        !state.current ||
        state.current.document !== document ||
        state.current.revision !== revision ||
        phase(s) !== 'idle'
    )
        throw refusal('editor.changed-meanwhile');
    if (inputPending(s)) throw holding(s);
    state.busy = true;
    state.wantedRender = false;
    state.renderSchedule.consume();
    deps.publication.retire();
    deps.status();
    try {
        await renderStory(s, story, document, revision);
    } finally {
        state.busy = false;
        deps.status();
        void pump(s);
    }
}
