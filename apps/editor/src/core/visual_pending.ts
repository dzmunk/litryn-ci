// Input typed while an edit lands (EDITOR_APP "One keyboard owner"): the page's one input
// field keeps the keyboard and hands each key here, through the frame bridge, never by moving
// focus. The continuation keeps what the keys mean until the page shows its exact next caret;
// anything it cannot keep ends it, the input it holds retained for recovery.
import { say } from '../messages/say';
import type { CaretMove } from './visual_continuation';
import { afterCompletion, continueVisual, continueWhenSettled } from './visual_continue';
import { type VisualInput, interrupt, preview } from './visual_input_state';
import { takeText, waitText } from './visual_text_press';

/** What the page hands over: committed text, a paste, a line break (Shift+Enter), an action (Enter
 * 1, Backspace 2, Delete 3), a deletion by word (2 or 3), a caret key (an arrow, Home, End, PageUp
 * or PageDown) or a press, or a cancel (Escape). */
export type PendingKind = 'text' | 'paste' | 'break' | 'action' | 'word' | 'move' | 'cancel';

/** Begins a continuation at the current revision; one that ended holding unsent input lets none
 * begin. */
export function beginHere(v: VisualInput) {
    const { continuation } = v.state,
        current = v.deps.session.current;
    if (!current || !continuation.begin(current.document, current.revision)) return false;
    // What lands now is not this input's own.
    v.state.anywhere = true;
    // Begun at a range (an edit made while its page settles), it acts on that range.
    continuation.moved = preview(v)?.selectionState().nativeSelection?.collapsed === false;
    return true;
}

/** The continuation that takes a key: the open one, else one begun here (a key typed after the
 * continuation ended, before the page brought by its last edit placed its caret: kept, never
 * refused). */
function taking(v: VisualInput) {
    if (v.state.continuation.open) return { began: false };
    return beginHere(v) ? { began: true } : null;
}

/** Whether the shown page is current and idle, with no caret: no edit lands and none is on its
 * way. */
function settledWithoutCaret(v: VisualInput) {
    return v.deps.publication.upToDate() && !preview(v)?.selectionState().nativeSelection;
}

/** A press made as the page came, with nothing typed waiting: taken at once, where its text is,
 * and still down it drags on. */
function pressHere(v: VisualInput, move: CaretMove, win?: Window) {
    const p = preview(v);
    p?.carryPresses?.(p.publication, [move.press!], true);
    if (!p?.moveCaret?.(p.publication, move)) return;
    // On a page still pending it waits for every page, as a press carried would.
    waitText(v, move, win);
    if (!v.state.completing) takeText(v, move);
}

/** A continuation a key began goes on once nothing else is in flight. */
function dispatch(v: VisualInput) {
    if (!v.deps.session.busy && v.deps.publication.upToDate()) void continueVisual(v);
    else void continueWhenSettled(v);
}

/** Takes a caret key or a deletion whose place may stand on a page still pending (`kind` 'move',
 * 'action' or 'word', `ask` the page a deletion reaches): it is made once that page is exact,
 * what is typed after it following. */
export function awaitPages(v: VisualInput, kind: PendingKind, value: unknown, ask?: number) {
    const { state, deps } = v;
    const intention =
        kind === 'move'
            ? { text: '', action: 0, move: value as CaretMove }
            : {
                  text: '',
                  action: value as number,
                  ...(kind === 'word' ? { word: true } : {}),
                  ...(Number.isSafeInteger(ask) ? { ask } : {}),
              };
    if (!state.continuation.open && !beginHere(v)) return deps.message(say('input.move-again'));
    void afterCompletion(v, intention);
}

/** What to do again when no continuation takes the input: retype it, unless this says. */
const AGAIN = { paste: 'input.paste-again', move: 'input.move-again' } as const;

/** Takes what the page in `win` handed over while an edit lands. */
export function pendingInput(v: VisualInput, kind: PendingKind, value: unknown, win?: Window) {
    const { state, deps } = v;
    if (kind === 'cancel') return interrupt(v, 'cancelled');
    // A page that is shown and settled with no caret has nowhere to carry the key to; a press
    // places it.
    if (!state.continuation.open && settledWithoutCaret(v)) {
        if (kind === 'move' && (value as CaretMove).press)
            return pressHere(v, value as CaretMove, win);
        return deps.message(say('input.place-caret'));
    }
    const took = taking(v);
    if (!took) return deps.message(say(AGAIN[kind as keyof typeof AGAIN] ?? 'input.retype'));
    const { continuation } = state;
    if (kind === 'text') {
        if (typeof value !== 'string' || !continuation.append(value)) {
            interrupt(v, 'text-refused');
            deps.message(say('input.retype'));
            return;
        }
    } else if (kind === 'paste') {
        const { text: raw, source } = value as { text: string; source: string };
        const text = raw.replace(/\r\n?/g, '\n');
        if (
            deps.source.composing ||
            deps.session.current?.document !== continuation.document ||
            !continuation.appendPaste(text, source)
        ) {
            interrupt(v, 'paste-refused');
            deps.message(say('input.paste-again'));
            return;
        }
    } else if (kind === 'break') {
        if (!continuation.appendBreak()) {
            interrupt(v, 'limit');
            return;
        }
    } else if (kind === 'action' || kind === 'word') {
        if (!continuation.appendAction(value as number, kind === 'word')) {
            interrupt(v, 'limit');
            return;
        }
    } else if (kind === 'move') {
        if (!continuation.appendMove(value as CaretMove)) {
            interrupt(v, 'limit');
            deps.message(say('input.move-again'));
            return;
        }
        // A press waits its turn, held to the rule of presses that meet pending work.
        waitText(v, value as CaretMove, win);
    } else return;
    if (took.began) dispatch(v);
}

/** Whether input the person has not yet seen land holds the document. */
function holding(v: VisualInput) {
    return (
        v.deps.source.composing ||
        v.state.continuation.open ||
        !!v.deps.publication.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
    );
}

/** Opening a menu is navigation, not an edit: the page keeps the keyboard while input waits.
 * Choosing an item is then admitted or refused as usual. */
function onPointer(v: VisualInput, event: PointerEvent) {
    const target = event.target instanceof Element ? event.target : null;
    if (target?.closest('[aria-haspopup]') && holding(v)) event.preventDefault();
}

/** What was typed goes on landing at the page's caret when the person goes elsewhere (a press in
 * the editor, another window): nothing there moves that caret. The tab going away ends it. */
export function watchInput(v: VisualInput) {
    document.addEventListener('pointerdown', (event) => onPointer(v, event), true);
    window.addEventListener('pagehide', () => interrupt(v, 'page-hidden'));
}
