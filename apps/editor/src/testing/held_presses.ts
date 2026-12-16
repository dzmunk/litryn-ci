// The canvas's waiting press as the tests of presses in text drive it (ui/canvas/text_press.ts
// holds the real one): the press waiting, how each ended, and the drag of one taken still down.
import type { PagePress, TextCarrier, TextEnd, TextPresses } from '../core/visual_text_press';

type Heard = Parameters<TextPresses['wait']>[2];

/** Holds the presses of `input`'s page; `shown.under` names the text under the pointer. */
export function heldPresses(input: { holdPresses(presses: TextPresses): void }) {
    let waiting: { press: PagePress; page: Document; heard: Heard; to: boolean } | null = null;
    const held = {
        /** How each press that waited ended before its turn, and those taken. */
        ended: [] as (TextEnd | 'taken' | 'dropped')[],
        carrier: null as TextCarrier | null,
        get waiting() {
            return !!waiting;
        },
        /** The pointer moves with the button down, then perhaps comes up. */
        moved(up = false) {
            if (!waiting) return;
            waiting.to = true;
            if (!up) return;
            waiting.press.down = false;
            waiting.heard.released(waiting.page, 1, 1);
        },
        end(why: TextEnd) {
            const was = waiting;
            waiting = null;
            if (was) held.ended.push(why);
            was?.heard.ended(why);
        },
    };
    input.holdPresses({
        wait(press, page, heard) {
            held.end('replaced');
            waiting = { press, page, heard, to: false };
        },
        take(press) {
            if (waiting?.press !== press) return null;
            const { to } = waiting;
            waiting = null;
            held.ended.push('taken');
            return {
                down: press.down,
                to: to ? { x: 1, y: 1 } : null,
                carry: (carrier) => void (held.carrier = carrier),
            };
        },
        follow() {},
        drop() {
            if (!waiting) return;
            waiting = null;
            held.ended.push('dropped');
        },
    });
    return held;
}
