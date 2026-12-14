// The session's publication work: proof export of the current complete publication, a typed
// publication change as one native command, and the story the preview shows.
import { Refusal, refusal, say } from '../messages/say';
import type { ProofRequest, PublishingChange, Snapshot } from '../protocol';
import { command } from './session_command';
import { adopt } from './session_adopt';
import { finishQuery, pump, sourceBarrier } from './session_queue';
import { problemText } from './session_queries';
import { fitRefusal, treeRefusal } from './session_refusals';
import { type Session, inputPending, phase, sectioned } from './session_state';

// The changes that create declarations, written in the editor's declaration format.
const CREATES = [
    'frame-create',
    'frame-auto',
    'page-create',
    'graphic-edit',
    'image-edit',
    'style-create',
    'flow-set',
    'frame-fit',
    'page-tree',
    'paragraph-fields',
    'table-join',
    'paragraph-kind',
    'use-place',
];

function validProof(request: ProofRequest) {
    const { kind } = request,
        page = kind === 'svg' ? request.page : undefined,
        time = kind === 'pdfx' ? request.time : undefined;
    return !(
        !['preflight', 'pdf', 'svg', 'pdfx'].includes(kind) ||
        (kind === 'svg' && (!Number.isInteger(page) || page! < 0 || page! >= 32)) ||
        (kind === 'pdfx' && (!Number.isSafeInteger(time) || time! < 0)) ||
        (kind !== 'preflight' && request.problems !== undefined && request.problems !== true)
    );
}

/** The proof's answer, checked to belong to the publication it was asked of. */
function checkProof(
    s: Session,
    request: ProofRequest,
    result: Snapshot,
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
): Promise<Snapshot> {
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
        const result = await deps.post(kind === 'preflight' ? 'preflight' : 'proof-export', {
            document,
            revision,
            publication,
            ...(kind === 'preflight' ? {} : { format: kind }),
            ...(kind === 'svg' ? { proofPage: request.page } : {}),
            ...(kind === 'pdfx' ? { time: request.time } : {}),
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

export async function changePublishing(
    s: Session,
    intention: PublishingChange,
    document: string,
    revision: string,
) {
    const { state, deps } = s;
    const sourceFormat = deps.declarations();
    if (inputPending(s)) throw holding(s);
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
        CREATES.includes(kind) ? { ...payload, sourceFormat } : payload,
    );
    if (kind === 'frame-fit' && next?.status && next.fit) throw fitRefusal(next.fit.outcome);
    if (next?.status && next.treeRefusal) throw treeRefusal(next.treeRefusal);
    if (next?.status && next.refusalProblem)
        throw refusedValue(intention, (await problemText(next.refusalProblem))!);
    if (!next || next.status) throw new ChangeRefused(say('session.change-refused'));
}

/** The labels of a paragraph box's line paints, as Properties shows them. */
const LINE_LABELS: Readonly<Record<string, string>> = {
    stroke: 'Stroke',
    'rule-top': 'Rule above',
    'rule-bottom': 'Rule below',
};

/** What a change refused with a problem gave: a fill's value (the problem names what a fill
 * accepts), a field bound to a shared value, an element's style, a line's paint or a first line's
 * style, a language's hyphenation exceptions, a placed use, a paper, else the image it placed. */
function refusedValue(intention: PublishingChange, problem: string) {
    const fill =
        intention.kind === 'box-edit' && intention.field === 'fill'
            ? intention.value
            : intention.kind === 'paragraph-fields' && intention.box?.field === 'fill'
              ? intention.box.value
              : undefined;
    if (fill !== undefined) return refusal('session.fill-refused', { value: fill, problem });
    if (intention.kind === 'paragraph-fields' && intention.bound)
        return refusal('session.bound-refused', { ...intention.bound, problem });
    if (intention.kind === 'paragraph-fields' && intention.counted?.field === 'style')
        return refusal('session.style-refused', { value: intention.counted.value, problem });
    // A line's paint, and the style a first line takes, by the field's label.
    const box = intention.kind === 'paragraph-fields' ? intention.box : undefined;
    const line = box && LINE_LABELS[box.field];
    if (line) return refusal('session.field-refused', { field: line, value: box.value, problem });
    const lined = intention.kind === 'paragraph-fields' ? intention.paragraph : undefined;
    if (lined?.field === 'first-line-style')
        return refusal('session.field-refused', {
            field: 'First line style',
            value: lined.name ?? '',
            problem,
        });
    if (intention.kind === 'use-place')
        return refusal('session.use-refused', { artwork: intention.artwork, problem });
    if (intention.kind === 'hyphenate-exceptions')
        return refusal('session.field-refused', {
            field: `Exceptions in ${intention.language}`,
            value: intention.words,
            problem,
        });
    return refusal(
        intention.kind === 'flow-set' ? 'session.paper-refused' : 'session.image-refused',
        {
            problem,
        },
    );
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
    if (next.status || next.preview !== 'current') throw refusal('editor.not-current');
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
