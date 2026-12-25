// A press in the page's text made while what was typed before it lands (EDITOR_APP "A press that
// meets pending work"): the continuation orders it among the keys, and the canvas's one waiting
// press holds it meanwhile (ui/canvas/text_press.ts): marked busy at once, its pointer heard on
// every page shown while it lasts, its release kept as a place in the text, given up by Escape,
// another tool or ten seconds untaken. Taken still down, the drag goes on on the page then shown.
import { say } from '../messages/say';
import type { CaretMove } from './visual_continuation';
import { type VisualInput, interrupt, preview } from './visual_input_state';

/** The page's own account of a press (`litrynPress` in app/evaluated_preview.js), which the page
 * keeps following through each edit; the editor adds what became of its pointer. */
export type PagePress = {
    /** Its pointer, where it was pressed in its window, and whether the button is still down. */
    pointer: number;
    client: [number, number];
    down: boolean;
    /** Where its pointer came up while it waited, as a place in the text (`litrynTextPlaces`),
     * followed with the press's own: the selection reaches it. */
    toPlace?: object | null;
    /** Given up before its turn: by another tool quietly, or said once ten seconds passed. */
    ended?: 'quiet' | 'said';
};

/** Why a waiting press ended before its turn. */
export type TextEnd = 'escape' | 'tool' | 'late' | 'replaced';

/** A press taken still down: the pointer's moves and release, in the coordinates of the window
 * it was last followed onto, while its document is the one shown (`live`). */
export type TextCarrier = {
    live(): boolean;
    move(x: number, y: number): void;
    end(x: number, y: number): void;
};

/** The canvas's waiting press, as it holds presses in text (ui/canvas/text_press.ts). */
export interface TextPresses {
    /** Holds `press`, made on `page`, as the one waiting press, ending any other. */
    wait(
        press: PagePress,
        page: Document,
        heard: {
            /** Its pointer came up at `x`, `y` of `page`. */
            released(page: Document, x: number, y: number): void;
            ended(why: TextEnd): void;
        },
    ): void;
    /** Takes `press` if it still waits: whether it is down, and where its pointer has gone. */
    take(press: PagePress): {
        down: boolean;
        to: { x: number; y: number } | null;
        carry(carrier: TextCarrier): void;
    } | null;
    /** The waiting press is heard on `page` too. */
    follow(page: Document): void;
    /** Ends the waiting press in text without a word: the continuation holding it ended. */
    drop(): void;
}

/** Holds the press `move` carries from `win`, waiting its turn. */
export function waitText(v: VisualInput, move: CaretMove, win: Window | undefined) {
    const press = move.press as PagePress | undefined,
        { presses } = v.state;
    if (!press || !presses || !win?.document) return;
    presses.wait(press, win.document, {
        released(page, x, y) {
            press.toPlace = page.defaultView?.litrynPreview?.placeAt?.(x, y) ?? null;
        },
        ended(why) {
            if (why === 'escape') return interrupt(v, 'cancelled');
            if (why === 'tool') press.ended = 'quiet';
            else if (why === 'late') {
                press.ended = 'said';
                v.deps.message(say('editor.still-updating'));
            }
        },
    });
}

/** The press `move` carries, its caret placed: one still down drags on, from where its pointer
 * went meanwhile. */
export function takeText(v: VisualInput, move: CaretMove) {
    const taken = move.press && v.state.presses?.take(move.press as PagePress);
    if (!taken?.down) return;
    const drag = (x: number, y: number) => {
        const p = preview(v);
        p?.dragTo?.(p.publication, x, y);
    };
    if (taken.to) drag(taken.to.x, taken.to.y);
    // Another document or source replacing this one ends it.
    const { document } = v.deps.session.current ?? {};
    taken.carry({
        live: () => v.deps.session.current?.document === document,
        move: drag,
        end: drag,
    });
}

/** A press whose turn came on text that has gone, or that was given up: true when something typed
 * after it waits, to be kept, never written elsewhere; else a press not yet said is said. */
export function pressLost(v: VisualInput, move: CaretMove) {
    const press = move.press as PagePress;
    v.state.presses?.take(press);
    if (v.state.continuation.pending) return true;
    if (!press.ended) v.deps.message(say('input.press-again'));
    return false;
}
