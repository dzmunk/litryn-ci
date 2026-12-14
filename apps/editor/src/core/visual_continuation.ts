/** A caret key (an arrow, Home, End, PageUp or PageDown): an arrow by word or paragraph with
 * `unit`, Home and End to the story's edge with it; extending the selection with `shift`. */
export type CaretMove = { key: string; shift: boolean; unit: boolean };
const CARET_KEYS = [
    'ArrowLeft',
    'ArrowRight',
    'ArrowUp',
    'ArrowDown',
    'Home',
    'End',
    'PageUp',
    'PageDown',
];

// Bounded committed intentions only. Neither stops nor source positions survive
// a publication here; the host must reacquire the next exact relocated caret.
export class VisualContinuation {
    readonly maxEvents = 256;
    readonly maxBytes = Number.MAX_SAFE_INTEGER;
    private values: {
        text: string;
        bytes: number;
        action: number;
        separate?: boolean;
        move?: CaretMove;
    }[] = [];
    /** A carried caret key has moved the page's caret since the last command: the selection it
     * made, a caret or a range, is the next command's. */
    moved = false;
    private bytes = 0;
    active = false;
    document = '';
    revision = '';
    recovery = '';
    recoveryActions: { text: string; action: number }[] = [];
    begin(document: string, revision: string) {
        if (this.active || this.values.length || this.recovery || this.recoveryActions.length)
            return false;
        this.active = true;
        this.document = document;
        this.revision = revision;
        return true;
    }
    append(text: string) {
        return this.appendText(text, false);
    }
    appendPaste(text: string) {
        return this.appendText(text, true);
    }
    // Shift+Enter: a line break, a command of its own as a paste is.
    appendBreak() {
        return this.appendText('\n', true);
    }
    private appendText(text: string, separate: boolean) {
        if (
            !this.active ||
            !text.length ||
            !text.isWellFormed() ||
            (separate ? /[\x00-\x08\x0b-\x1f\x7f]/ : /[\r\n\0]/).test(text)
        )
            return false;
        const bytes = new TextEncoder().encode(text).length;
        if (this.values.length === this.maxEvents || bytes > this.maxBytes - this.bytes)
            return false;
        this.values.push({ text, bytes, action: 0, separate });
        this.bytes += bytes;
        return true;
    }
    appendMove(move: CaretMove) {
        if (
            !this.active ||
            !CARET_KEYS.includes(move?.key) ||
            (move.key.startsWith('Page') && move.unit) ||
            this.values.length === this.maxEvents
        )
            return false;
        this.values.push({
            text: '',
            bytes: 0,
            action: 0,
            move: { key: move.key, shift: !!move.shift, unit: !!move.unit },
        });
        return true;
    }
    appendAction(action: number) {
        if (!this.active || ![1, 2, 3].includes(action) || this.values.length === this.maxEvents)
            return false;
        this.values.push({ text: '', bytes: 0, action });
        return true;
    }
    // A paste is its own command and no key typed: it names no typing run (EDITOR_APP "Typing
    // and Undo").
    takeCommand(): { text: string; action: number; paste?: boolean; move?: CaretMove } | null {
        if (!this.active || !this.values.length) return null;
        if (this.values[0].action || this.values[0].move) return this.values.shift()!;
        if (this.values[0].separate) {
            const value = this.values.shift()!;
            this.bytes -= value.bytes;
            return { text: value.text, action: 0, paste: true };
        }
        let text = '',
            bytes = 0;
        while (
            this.values.length &&
            !this.values[0].action &&
            !this.values[0].separate &&
            !this.values[0].move &&
            // Typing coalesces into commands of about 64 KiB; one larger value goes alone.
            (!text.length || this.values[0].bytes <= 65536 - bytes)
        ) {
            const next = this.values.shift()!;
            text += next.text;
            bytes += next.bytes;
            this.bytes -= next.bytes;
        }
        return { text, action: 0 };
    }
    // The next intention's action: 0 text or a caret key, 1 Enter, 2 Backspace, 3 Delete; -1
    // when none.
    nextAction() {
        return this.values.length ? this.values[0].action : -1;
    }
    countAction(action: number) {
        let count = 0;
        for (const value of this.values) {
            if (value.action !== action || value.move) break;
            count++;
        }
        return count;
    }
    consumeActions(action: number, count: number) {
        if (!Number.isInteger(count) || count < 0 || count > this.countAction(action))
            throw Error('Invalid continuation consumption');
        this.values.splice(0, count);
    }
    take() {
        return this.takeCommand()?.text || '';
    }
    interrupt(uncertain = '') {
        this.recovery = uncertain + this.values.map((v) => v.text).join('');
        // A caret key moves nothing in the text kept.
        const kept = this.values.filter((v) => !v.move);
        this.recoveryActions = kept.some((v) => v.action)
            ? kept.map(({ text, action }) => ({ text, action }))
            : [];
        this.values = [];
        this.bytes = 0;
        this.active = false;
        this.moved = false;
    }
    finish() {
        if (this.values.length) throw Error('Unsent continuation');
        this.active = false;
        this.moved = false;
    }
    get pending() {
        return this.values.length;
    }
    get pendingBytes() {
        return this.bytes;
    }
}
