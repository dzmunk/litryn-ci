// A native command: the press's identity captured when it arrives, the turn it waits for, and
// the one transaction it becomes (EDITOR_APP "Ownership and commit boundary").
import { fault, say } from '../messages/say';
import type { Snapshot } from '../protocol';
import { adopt } from './session_adopt';
import { adoptCarried, pump, scheduleRender } from './session_queue';
import { editRefusal } from './session_refusals';
import { type Session, phase, renderAsked, waitQuery, waitTurn } from './session_state';

const READ_ONLY = ['export', 'mark'];
/** Nobody presses this one: where the caret stands now (core/visual_leave.ts). It says nothing. */
const LEAVE = 'paragraph-leave';
/** Made over the page as it stands, which is drawn anew only for what they commit. */
const OVER_PAGE = ['visual', LEAVE];
/** Settings of whole paragraphs. */
const PARAGRAPH = [
    'paragraph-fields',
    'paragraph-composition',
    'paragraph-style',
    'paragraph-kind',
];
const isHistory = (kind: string) => kind === 'undo' || kind === 'redo';

/** Whether the press still waits. Undo and Redo show the press taken at once; they wait out a
 * query, a render or an earlier press, and other work still refuses them. A Trust press is never
 * lost to work in flight: it waits out the source input before it, a render and a query (a
 * render it waits for starts no further one) and is sent when they settle, the control showing
 * it taken. Source composition and disconnection disable its control. */
function waits({ state, deps }: Session, kind: string) {
    if (!state.current || state.disconnected) return false;
    if (isHistory(kind)) return state.querying || (state.busy && state.busyYields);
    return !deps.source.composing && (state.querying || state.busy || state.pending.length > 0);
}

/** Why the press no longer applies, or null. Undo and Redo name a step from wherever history
 * stands, so a second press takes the next step instead of being refused as stale. */
function refusal(
    s: Session,
    kind: string,
    intended: { document: string; revision: string } | null,
    shown: string | null,
) {
    const { current } = s.state;
    const trust = kind === 'trust';
    if (
        intended &&
        current &&
        (intended.document !== current.document ||
            (trust && shown !== null
                ? current.projection !== shown
                : !isHistory(kind) &&
                  !READ_ONLY.includes(kind) &&
                  intended.revision !== current.revision))
    )
        return say(trust ? 'session.trust-changed' : 'editor.changed-meanwhile');
    if (!current) return say('editor.no-document');
    if (phase(s) !== 'idle') return say('editor.still-updating');
    return null;
}

/** After the command: its refusal or a render of what it committed. */
function report(s: Session, kind: string, next: Snapshot, onPage: boolean) {
    const { deps } = s;
    if (isHistory(kind) && next.postSelection) {
        /* Undo and Redo keep the keyboard where the person was (EDITING "Undo and Redo"). Pressed
         * on the page, it keeps it, its caret at the restored end (the publication's relocation);
         * pressed in the source pane, the shell moves focus there unless a menu, dialog or field
         * the person opened or moved to while the command ran holds it (moving it would close the
         * menu under the person's next click). The source pane takes the selection either way. */
        if (!onPage) deps.events.emit('focus-source');
        deps.source.reveal(next.postSelection.from);
        // An object's step selects that object and shows it, once its publication is read.
        const { from, to, object } = next.postSelection;
        if (object) deps.events.emit('history-object', { from, to, revision: next.revision });
    }
    // An object in text the change wrote is selected by where its call now starts, once the
    // publication of exactly this revision is read.
    if (!next.status && next.committed && typeof next.writtenObjectStart === 'number')
        deps.events.emit('object-written', {
            start: next.writtenObjectStart,
            revision: next.revision,
        });
    if (next.status) {
        if (kind !== LEAVE)
            deps.message(
                next.editRefusal ? editRefusal(next.editRefusal) : say('session.change-refused'),
            );
        return;
    }
    if (kind !== LEAVE) deps.message('');
    if (!READ_ONLY.includes(kind) && (!OVER_PAGE.includes(kind) || next.committed))
        scheduleRender(s, true);
}

async function send(s: Session, kind: string, extra: Record<string, unknown>, onPage: boolean) {
    const { state, deps } = s;
    const current = state.current!;
    state.busy = true;
    state.busyYields = isHistory(kind);
    if (!READ_ONLY.includes(kind))
        state.unanswered = { text: kind === 'visual' ? String(extra.text ?? '') : '' };
    const retiring = ![...OVER_PAGE, ...READ_ONLY].includes(kind);
    if (retiring)
        deps.publication.retire(
            kind === 'composition' || kind === 'composition-record' || kind === 'language',
        );
    deps.status();
    try {
        const body = {
            document: current.document,
            sequence: String(BigInt(current.highWater) + 1n),
            revision: current.revision,
            kind,
            ...extra,
        };
        // Typing on the page renders what it commits at once (`report`), in the same exchange.
        const exchange =
            kind === 'visual' ? await deps.exchange({ ...body, ...renderAsked(s) }) : null;
        const next = exchange ? exchange.reply : await deps.post('command', body);
        state.unanswered = null;
        state.reinstall = retiring && !!next.status && !next.committed;
        adopt(s, next);
        if (next.committed && PARAGRAPH.includes(kind)) deps.input.paragraphSet(next.revision);
        if (!state.disconnected) report(s, kind, next, onPage);
        if (exchange) await adoptCarried(s, exchange);
        return next;
    } catch (error) {
        // Whether the command was taken is unknown: nothing more is sent, the text is kept.
        fault(error);
        state.disconnected = true;
        if (state.unanswered?.text) state.unanswered = null;
        deps.message(say('session.lost-text-kept'));
        return null;
    } finally {
        state.busy = false;
        state.busyYields = false;
        deps.status();
        void pump(s);
    }
}

/** Where the press was: Undo and Redo keep the keyboard on the page when it held the caret there
 * (report); the page with no caret (a frame or a setting chosen) leaves it to Source. A page
 * another command is replacing shows none, and held one if it did when that was given. */
function caretOnPage({ state, deps }: Session) {
    const page = deps.publication.frame.contentWindow?.litrynPreview;
    state.caretShown =
        !!page?.selectionState().nativeSelection || (state.caretShown && !page?.isActive());
    return deps.input.onPage && state.caretShown;
}

export async function command(s: Session, kind: string, extra: Record<string, unknown> = {}) {
    const { state, deps } = s;
    const intended = state.current && {
        document: state.current.document,
        revision: state.current.revision,
    };
    const onPage = caretOnPage(s);
    // Trust is bound to the Lua bytes (LANGUAGE §9): a press trusts the source it was pressed
    // on, its revision, or with unacknowledged input the text shown.
    const shown =
        kind === 'trust' && state.pending.length && deps.source.ready ? deps.source.text() : null;
    // Every wait runs in this function, so nothing starts between the last of them and the
    // check below.
    const counter = isHistory(kind) ? 'historyWaiting' : kind === 'trust' ? 'trustWaiting' : null;
    if (counter) {
        state[counter]++;
        deps.status();
        while (waits(s, kind)) await waitTurn(s);
        state[counter]--;
    }
    while (state.querying) await waitQuery(s);
    // Read-only snapshots wait out a render or query instead of failing Save (pending source
    // still refuses).
    if (READ_ONLY.includes(kind))
        while (state.current && !state.disconnected && (state.busy || state.querying))
            await waitTurn(s);
    // Undo and Redo with no step to take once the work they waited for has landed (a key
    // pressed with the menu item disabled, or that work adding none) do nothing and say
    // nothing, as Word's (EDITOR_APP "Typing and Undo").
    const history = state.current;
    if (
        isHistory(kind) &&
        history &&
        phase(s) === 'idle' &&
        (kind === 'undo' ? history.cursor === 0 : history.cursor === history.steps)
    ) {
        deps.status();
        void pump(s);
        return null;
    }
    const refused = refusal(s, kind, intended, shown);
    if (refused) {
        if (kind !== LEAVE) deps.message(refused);
        if (isHistory(kind) || kind === 'trust') {
            deps.status();
            void pump(s);
        }
        return null;
    }
    return send(s, kind, extra, onPage);
}
