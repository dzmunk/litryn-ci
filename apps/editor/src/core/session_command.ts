// A native command: the press's identity captured when it arrives, the turn it waits for, and
// the one transaction it becomes (EDITOR_APP "Ownership and commit boundary").
import type { Text } from '@codemirror/state';
import { fault, Refusal, say } from '../messages/say';
import type { Snapshot } from '../protocol';
import type { Answers } from '../replies';
import { showsText } from '../source_delta';
import { beginsLine } from './caret_formats';
import { adopt } from './session_adopt';
import { answered, noted } from './session_given';
import { adoptCarried, pump, scheduleRender } from './session_queue';
import { editRefusal } from './session_refusals';
import { type Given, type Session, phase, renderAsked, waitQuery, waitTurn } from './session_state';

/** A publishing change interprets the refusal itself and gives it to the asking field or command. */
type RefusalOwner = 'session' | 'caller';

const READ_ONLY = ['export', 'mark'];
/** What leaves the text as it is: what is typed waits for none of it (core/session_given.ts). */
const KEEPS_TEXT = [...READ_ONLY, 'trust'];
/** Nobody presses this one: where the caret stands now (core/visual_leave.ts). It says nothing. */
const LEAVE = 'paragraph-leave';
/** Made over the page as it stands, which is drawn anew only for what they commit. */
const OVER_PAGE = [
    'visual',
    'paragraph-level',
    'element-style',
    'table-edit',
    'link-edit',
    'insert',
    LEAVE,
];
/** Settings of whole paragraphs. */
const PARAGRAPH = [
    'paragraph-fields',
    'paragraph-composition',
    'paragraph-style',
    'paragraph-kind',
];
const isHistory = (kind: string) => kind === 'undo' || kind === 'redo';

/** Whether the press still waits: Undo and Redo go once the source input before them, a composition,
 * a render and a query have ended. So does a Trust press, never lost to work in flight, the control
 * showing it taken; source composition and disconnection disable its control. No render starts
 * while a step of history is the next of what was given. */
function waits({ state, deps }: Session, kind: string) {
    if (!state.current || state.disconnected || !(isHistory(kind) || kind === 'trust'))
        return false;
    const working = state.querying || state.busy || state.pending.length > 0;
    return isHistory(kind) ? working || deps.source.composing : working && !deps.source.composing;
}

/** The session goes on with what waits. */
function goOn(s: Session, given: Given | null) {
    if (given && !given.answered) return answered(s, given);
    s.deps.status();
    void pump(s);
}

/** Why the press no longer applies, or null. Undo and Redo name a step from wherever history
 * stands, so a second press takes the next step instead of being refused as stale. */
function refusal(
    s: Session,
    kind: string,
    intended: { document: string; revision: string } | null,
    shown: Text | null,
) {
    const { current } = s.state;
    const trust = kind === 'trust';
    if (
        intended &&
        current &&
        (intended.document !== current.document ||
            (trust && shown !== null
                ? !showsText(current, shown)
                : !isHistory(kind) &&
                  !READ_ONLY.includes(kind) &&
                  intended.revision !== current.revision))
    )
        return say(trust ? 'session.trust-changed' : 'editor.changed-meanwhile');
    if (!current) return say('editor.no-document');
    if (s.state.disconnected) return say('editor.connection-lost');
    if (phase(s) !== 'idle') return say('editor.still-updating');
    return null;
}

/** After the command: its refusal or a render of what it committed. */
function report(
    s: Session,
    kind: string,
    next: Snapshot,
    onPage: () => boolean,
    retiring: boolean,
) {
    const { deps } = s;
    if (isHistory(kind) && next.postSelection) {
        /* Undo and Redo keep the keyboard where the person was (EDITING "Undo and Redo"). Pressed
         * on the page, it keeps it, its caret at the restored end (the publication's relocation);
         * pressed in the source pane, the shell moves focus there unless the person went to the
         * page while the command ran, or a menu, dialog or field they opened or moved to then holds
         * it (moving it would close the menu under the person's next click). The source pane takes
         * the selection either way. */
        if (!onPage()) deps.events.emit('focus-source');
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
                next.editRefusal
                    ? editRefusal(next.editRefusal).message
                    : say('session.change-refused'),
            );
        return;
    }
    if (kind !== LEAVE) deps.message('');
    if (!READ_ONLY.includes(kind) && (retiring || next.committed)) scheduleRender(s, true);
}

/** What made `next` leaves the caret to the text typed there after it: with what is chosen there,
 * where it is a setting of its paragraph, or a line or paragraph begun, and with the formats it kept
 * for it. */
function goesOn({ deps }: Session, kind: string, sent: Record<string, unknown>, next: Snapshot) {
    const set = PARAGRAPH.includes(kind);
    if (set) deps.input.paragraphSet();
    const stays = set || (kind === 'visual' && beginsLine(sent.action, sent.text, sent.source));
    if (stays || next.formatsKept) deps.input.formatsOver(next.revision, stays, !!next.formatsKept);
}

async function send(
    s: Session,
    kind: string,
    extra: Record<string, unknown>,
    onPage: () => boolean,
    given: Given | null,
    owner: RefusalOwner,
    within?: (next: Snapshot) => Promise<void>,
) {
    const { state, deps } = s;
    const current = state.current!;
    state.busy = true;
    if (!KEEPS_TEXT.includes(kind))
        state.unanswered = { text: kind === 'visual' ? String(extra.text ?? '') : '' };
    const inserting = kind === 'image-edit' && extra.operation === 'insert';
    const retiring = !inserting && !OVER_PAGE.includes(kind) && !READ_ONLY.includes(kind);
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
        const sent = state.unanswered;
        state.unanswered = null;
        state.reinstall = retiring && !!next.status && !next.committed;
        adopt(s, next);
        // Made, and not in the source shown: what a Save of this page lacks.
        if (state.unjoined) state.unanswered = sent;
        if (next.committed) goesOn(s, kind, extra, next);
        if (!state.disconnected && (!next.status || owner === 'session'))
            report(s, kind, next, onPage, retiring);
        // What was done in Source behind it does not wait for its page.
        if (given) answered(s, given);
        if (exchange) await adoptCarried(s, exchange);
        if (within && !next.status) await within(next);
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
        goOn(s, given);
    }
}

/** Where the press was: Undo and Redo keep the keyboard on the page when it held the caret there
 * (report); the page with no caret (a frame or a setting chosen) leaves it to Source. A page
 * another command is replacing shows none, and held one if it did when that was given. Whether the
 * page has the keyboard once they are answered: also where the person has gone to it since. */
function caretOnPage({ state, deps }: Session) {
    const page = deps.publication.frame.contentWindow?.litrynPreview;
    const shown = (state.caretShown =
        !!page?.selectionState().nativeSelection || (state.caretShown && !page?.isActive()));
    const pressed = deps.input.onPage;
    return () => deps.input.onPage && (shown || !pressed);
}

/** `given`: what it was given as, where that was noted before; null for what leaves the text as it
 * is. `within`: what is asked once it is made and before anything else is sent; it never fails. */
export async function command(
    s: Session,
    kind: string,
    extra: Record<string, unknown> = {},
    given = KEEPS_TEXT.includes(kind) ? null : noted(s, isHistory(kind)),
    owner: RefusalOwner = 'session',
    within?: (next: Snapshot) => Promise<void>,
) {
    const { state, deps } = s;
    const intended = state.current && {
        document: state.current.document,
        revision: state.current.revision,
    };
    const onPage = caretOnPage(s);
    // Trust is bound to the Lua bytes (LANGUAGE §9): a press trusts the source it was pressed
    // on, its revision, or with unacknowledged input the text shown.
    const shown =
        kind === 'trust' && state.pending.length && deps.source.ready ? deps.source.doc() : null;
    const trust = kind === 'trust';
    if (trust) state.trustWaiting++;
    if (isHistory(kind) || trust) deps.status();
    if (given) given.running = true;
    // Every wait runs in this function, so nothing starts between the last of them and the
    // check below.
    while (waits(s, kind)) await waitTurn(s);
    if (trust) state.trustWaiting--;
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
        goOn(s, given);
        return null;
    }
    const refused = refusal(s, kind, intended, shown);
    if (refused) {
        if (owner === 'session' && kind !== LEAVE) deps.message(refused);
        if (given || trust) goOn(s, given);
        if (owner === 'caller') throw new Refusal(refused);
        return null;
    }
    return send(s, kind, extra, onPage, given, owner, within);
}

/** The session's export snapshot and the project packed of it, in one turn: what is typed meanwhile
 * waits behind both and is in neither. `packing` hears that the snapshot is made. Null where the
 * session gives none. */
export async function captureProject(s: Session, packing: () => void) {
    const asked: { project?: Promise<Answers['project-snapshot']> } = {};
    const pack = async ({ document, revision, snapshot }: Snapshot) => {
        packing();
        asked.project = s.deps.ask('project-snapshot', { document, revision, snapshot });
        await asked.project.catch(() => {});
    };
    const snapshot = await command(s, 'export', {}, null, 'session', pack);
    return snapshot && asked.project ? { snapshot, project: await asked.project } : null;
}
