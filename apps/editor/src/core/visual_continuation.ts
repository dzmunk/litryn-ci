// Bounded committed intentions only. Neither stops nor source positions survive
// a publication here; the host must reacquire the next exact relocated caret.
export class VisualContinuation {
    readonly maxEvents = 256;
    readonly maxBytes = Number.MAX_SAFE_INTEGER;
    private values: { text: string; bytes: number; action: number; separate?: boolean }[] = [];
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
    appendAction(action: number) {
        if (!this.active || ![1, 2, 3].includes(action) || this.values.length === this.maxEvents)
            return false;
        this.values.push({ text: '', bytes: 0, action });
        return true;
    }
    // A paste is its own command and no key typed: it names no typing run (EDITOR_APP "Typing
    // and Undo").
    takeCommand(): { text: string; action: number; paste?: boolean } | null {
        if (!this.active || !this.values.length) return null;
        if (this.values[0].action) return this.values.shift()!;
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
    // The next intention's action: 0 text, 1 Enter, 2 Backspace, 3 Delete; -1 when none.
    nextAction() {
        return this.values.length ? this.values[0].action : -1;
    }
    countAction(action: number) {
        let count = 0;
        for (const value of this.values) {
            if (value.action !== action) break;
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
        this.recoveryActions = this.values.some((v) => v.action)
            ? this.values.map(({ text, action }) => ({ text, action }))
            : [];
        this.values = [];
        this.bytes = 0;
        this.active = false;
    }
    finish() {
        if (this.values.length) throw Error('Unsent continuation');
        this.active = false;
    }
    get pending() {
        return this.values.length;
    }
    get pendingBytes() {
        return this.bytes;
    }
}
