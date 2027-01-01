// A press in the page's text, held as the canvas's one waiting press while what was typed before
// it lands (EDITOR_APP "A press that meets pending work"; core/visual_text_press.ts): busy at once
// on each page shown while it waits, heard wherever its pointer goes (waiting_press.ts
// `followPress`), its release kept as a place in the text; Escape, another tool or ten seconds
// untaken give it up. The typing's continuation takes it in its turn, never an installation; taken
// still down, its drag goes on on whichever page is then shown.
import type { PagePress, TextPresses } from '../../core/visual_text_press';
import { setBusy } from '../kit/dom';
import type { Gestures, TextPress } from './installation';
import { carryPress, endPress, followPress, hold, pressLife } from './waiting_press';

type Heard = Parameters<TextPresses['wait']>[2];

/** `press` is heard on `page`, and shown busy there. */
function busy(gestures: Gestures, press: TextPress, page: Document) {
    followPress(gestures, press, page);
    setBusy(page.documentElement, true);
    press.busy.add(page);
}

/** The press `described`, made on `page` with the tool `tool`, waiting; `unplaced`, for what the
 * canvas draws there too (a right click for the text menu is the text's). */
function wait(
    gestures: Gestures,
    described: PagePress,
    page: Document,
    heard: Heard,
    tool: string,
    unplaced: boolean,
) {
    gestures.release();
    // A drag carried onto a page left pending waits for it as a press of its own.
    const { carried } = gestures;
    if (carried?.kind === 'text' && carried.pointer === described.pointer)
        endPress(gestures, carried);
    const press: TextPress = {
        kind: 'text',
        described,
        tool,
        unplaced: unplaced && !described.keys.menu,
        pointer: described.pointer,
        x: described.client[0],
        y: described.client[1],
        down: described.down,
        keyboard: false,
        timer: setTimeout(() => {}, 0),
        busy: new Set(),
        restore() {
            for (const shown of press.busy) setBusy(shown.documentElement, false);
            press.busy.clear();
        },
        released: heard.released,
        placed: heard.placed,
        ends: heard.ended,
        ...pressLife(page),
    };
    hold(gestures, press);
    busy(gestures, press, page);
}

/** No longer waiting: neither busy nor timed. */
function unwait(gestures: Gestures, press: TextPress) {
    gestures.waiting = null;
    clearTimeout(press.timer);
    press.restore();
}

/** The presses in text the canvas holds, made with the tool `tool()` names; `unplaced()`, whether
 * the one now made waits for what the canvas draws there too, which `draw` has it do. */
export function textPresses(
    gestures: Gestures,
    tool: () => string,
    unplaced = () => false,
    draw = () => {},
): TextPresses {
    const waiting = () => (gestures.waiting?.kind === 'text' ? gestures.waiting : null);
    return {
        wait: (described, page, heard) =>
            wait(gestures, described, page, heard, tool(), unplaced()),
        unplaced,
        awaits(described) {
            const press = waiting();
            if (press?.described !== described || !press.unplaced) return false;
            press.turn = true;
            queueMicrotask(draw);
            return true;
        },
        take(described) {
            const press = waiting();
            if (press?.described !== described) return null;
            unwait(gestures, press);
            // Released, or still down but given no carrier at once, nothing hears it any more.
            if (!press.down) endPress(gestures, press);
            else queueMicrotask(() => press.carrier || endPress(gestures, press));
            return {
                down: press.down,
                to: press.to ?? null,
                carry(carrier) {
                    carryPress(gestures, press.page, press, {
                        live: () => carrier.live(),
                        move: (at) => carrier.move(at.clientX, at.clientY),
                        end: (at) => carrier.end(at.clientX, at.clientY),
                        // Nothing to commit: the selection stands where the drag left it, as
                        // when the page's own drag is cancelled.
                        cancel() {},
                    });
                },
            };
        },
        follow(page) {
            const press = waiting();
            if (press) busy(gestures, press, page);
            const carried = gestures.carried;
            if (carried?.kind === 'text') followPress(gestures, carried, page);
        },
        drop() {
            const press = waiting();
            if (!press) return;
            unwait(gestures, press);
            endPress(gestures, press);
        },
    };
}
