// The canvas's waiting press as the tests of presses in text drive it (ui/canvas/text_press.ts
// holds the real one): the press waiting, how each ended, and the drag of one taken still down.
import type { PagePress, TextCarrier, TextEnd, TextPresses } from '../core/visual_text_press';

type Heard = Parameters<TextPresses['wait']>[2];

class HeldPresses implements TextPresses {
    /** Whether the press made next falls where the canvas has yet to draw. */
    undrawn = false;
    /** How often the canvas was asked to draw where the press whose turn has come was made. */
    asked = 0;
    /** How each press that waited ended before its turn, and those taken. */
    readonly ended: (TextEnd | 'taken' | 'dropped')[] = [];
    carrier: TextCarrier | null = null;
    private press: { made: PagePress; page: Document; heard: Heard; to: boolean } | null = null;

    get waiting() {
        return !!this.press;
    }

    /** The canvas has drawn there: the press is the text's, or an `object`'s. */
    drew(whose: 'text' | 'object') {
        this.undrawn = false;
        if (whose === 'object') this.end('object');
        else this.press?.heard.placed();
    }

    /** The pointer moves with the button down, then perhaps comes up. */
    moved(up = false) {
        if (!this.press) return;
        this.press.to = true;
        if (!up) return;
        this.press.made.down = false;
        this.press.heard.released(this.press.page, 1, 1);
    }

    end(why: TextEnd) {
        const { press } = this;
        this.press = null;
        if (press) this.ended.push(why);
        press?.heard.ended(why);
    }

    wait(made: PagePress, page: Document, heard: Heard) {
        this.end('replaced');
        this.press = { made, page, heard, to: false };
    }

    unplaced() {
        return this.undrawn;
    }

    awaits(made: PagePress) {
        if (this.press?.made !== made || !this.undrawn) return false;
        this.asked++;
        return true;
    }

    take(made: PagePress) {
        if (this.press?.made !== made) return null;
        const { to } = this.press;
        this.press = null;
        this.ended.push('taken');
        return {
            down: made.down,
            to: to ? { x: 1, y: 1 } : null,
            carry: (carrier: TextCarrier) => void (this.carrier = carrier),
        };
    }

    follow() {}

    drop() {
        if (!this.press) return;
        this.press = null;
        this.ended.push('dropped');
    }
}

/** Holds the presses of `input`'s page. */
export function heldPresses(input: { holdPresses(presses: TextPresses): void }) {
    const held = new HeldPresses();
    input.holdPresses(held);
    return held;
}
