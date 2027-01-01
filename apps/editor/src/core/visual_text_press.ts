// A press in the page's text made while what was typed before it lands (EDITOR_APP "A press that
// meets pending work"): the continuation orders it among the keys, and the canvas's one waiting
// press holds it meanwhile (ui/canvas/text_press.ts): marked busy at once, its pointer heard on
// every page shown while it lasts, its release kept as a place in the text, given up by Escape,
// another tool or ten seconds untaken. Taken still down, the drag goes on on the page then shown.
// So does a press made before the page's graph is read, on frames without their places or where the
// canvas has yet to draw: in its turn it waits for them, and a handle then standing there takes it.
import { say } from '../messages/say';
import type { CaretMove } from './visual_continuation';
import { type VisualInput, interrupt, preview, unmapped } from './visual_input_state';

/** The page's own account of a press (`litrynPress` in app/evaluated_preview.js), which the page
 * keeps following through each edit; the editor adds what became of its pointer. */
export type PagePress = {
    /** Its pointer, where it was pressed in its window, and whether the button is still down. */
    pointer: number;
    client: [number, number];
    down: boolean;
    /** The page it was made on and the point there, in that page's own coordinates, with its keys
     * (`menu`: a right click for the text menu). */
    page: number;
    x: number;
    y: number;
    keys: { shiftKey: boolean; altKey: boolean; ctrlKey: boolean; metaKey: boolean; menu?: true };
    /** The place in the text there: false on no text, null while only the point is known. */
    place?: object | false | null;
    /** Where its pointer came up while it waited, as a place in the text (`litrynTextPlaces`),
     * followed with the press's own: the selection reaches it. Undefined where the page could not
     * say: the point it came up at then does. */
    toPlace?: object | null;
    /** Given up before its turn: by another tool quietly, or said once ten seconds passed. */
    ended?: 'quiet' | 'said';
};

/** Why a waiting press ended before the text took it: in its turn, an `object` did. */
export type TextEnd = 'escape' | 'tool' | 'late' | 'replaced' | 'object';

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
            /** The canvas has drawn where it was made, and it is the text's. */
            placed(): void;
            ended(why: TextEnd): void;
        },
    ): void;
    /** Whether the press now made on the page fell where the canvas has yet to draw. */
    unplaced(): boolean;
    /** Whether `press`, its turn come, still waits for what the canvas draws where it was made,
     * which it is asked for: `placed` or `ended` then says whose it is. */
    awaits(press: PagePress): boolean;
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

/** Holds the press `move` carries from `win`, waiting its turn; `goOn` continues what waits once
 * the canvas has said whose it is, or it was given up in its turn. */
export function waitText(
    v: VisualInput,
    move: CaretMove,
    win: Window | undefined,
    goOn: () => void,
) {
    const press = move.press as PagePress | undefined,
        { presses } = v.state;
    if (!press) return;
    if (unmapped(v)) press.place = null;
    if (!presses || !win?.document) return;
    presses.wait(press, win.document, {
        released(page, x, y) {
            if (unmapped(v)) delete press.toPlace;
            else press.toPlace = page.defaultView?.litrynPreview?.placeAt?.(x, y) ?? null;
        },
        placed: () => void (v.state.placing && goOn()),
        ended(why) {
            if (why === 'escape') return interrupt(v, 'cancelled');
            if (why === 'object') return anObjects(v);
            if (why === 'replaced') return;
            press.ended = why === 'tool' ? 'quiet' : 'said';
            if (why === 'late') v.deps.message(say('editor.still-updating'));
            if (v.state.placing) goOn();
        },
    });
}

/** Whether the press whose turn has come waits for the canvas to draw where it was made. */
export function awaitsCanvas(v: VisualInput) {
    const { presses } = v.state;
    const [press] = v.state.continuation.presses;
    return (v.state.placing = !!press && !!presses?.awaits(press as PagePress));
}

/** The press whose turn had come is an object's: what was typed after it has no caret to go to. */
function anObjects(v: VisualInput) {
    const { continuation } = v.state;
    continuation.takeCommand();
    if (continuation.pending) interrupt(v, 'no-caret');
    else continuation.finish();
}

/** The presses that wait stand where their text now is, on the page shown. */
export function followPresses(v: VisualInput) {
    const { presses } = v.state.continuation,
        p = preview(v);
    if (presses.length) p?.carryPresses?.(p.publication, presses, v.state.anywhere);
    v.state.anywhere = false;
    // A waiting press is heard on the page that replaced the one it was made on.
    const page = v.deps.publication.frame.contentDocument;
    if (page) v.state.presses?.follow(page);
}

/** The press `move` carries, its caret placed: one still down drags on, from where its pointer
 * went meanwhile. */
export function takeText(v: VisualInput, move: CaretMove) {
    const press = move.press as PagePress | undefined,
        taken = press && v.state.presses?.take(press);
    if (!taken) return;
    const drag = (x: number, y: number, down = true) => {
        const p = preview(v);
        p?.dragTo?.(p.publication, x, y, press.pointer, down);
    };
    // Where its pointer went while it waited is part of the press: what follows it still does.
    if (taken.to && (taken.down || press.toPlace === undefined)) {
        v.state.moving = true;
        try {
            drag(taken.to.x, taken.to.y, taken.down);
        } finally {
            v.state.moving = false;
        }
    }
    if (!taken.down) return;
    // Another document or source replacing this one ends it.
    const { document } = v.deps.session.current ?? {};
    taken.carry({
        live: () => v.deps.session.current?.document === document,
        move: drag,
        end: (x, y) => drag(x, y, false),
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
