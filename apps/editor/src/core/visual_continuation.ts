import {
    type ActionEntry,
    extendAction,
    following,
    maxEntries as arrayCapacity,
    recoverActions,
    takeInputs,
    turnBytes,
} from './visual_actions.ts';
import type { Pages } from './session_completion';

/** A caret key (an arrow, Home, End, PageUp or PageDown): an arrow by word or paragraph with
 * `unit`, Home and End to the story's edge with it, `a` with it the whole story; extending the
 * selection with `shift`. Or a `press` on the page, as the page described it; `menu`, a right click
 * for the text menu, which leaves a selection it falls on. */
/** `ask`: the pages still pending the move reaches, which are asked for before it is made. */
export type CaretMove = {
    key: string;
    shift: boolean;
    unit: boolean;
    press?: object;
    menu?: boolean;
    ask?: Pages;
};
/** A command that takes its turn among the keys typed (core/visual_turns.ts): run in its turn, or
 * told it was dropped; one that `joins` runs with others that do straight after it. */
export interface Turn {
    readonly joins: boolean;
    /** Nothing is said of it when it waits long or is dropped. */
    readonly quiet?: boolean;
    run(): Promise<void>;
    dropped(): void;
}
/** What the person typed or pressed, waiting its turn. */
export type Intention = {
    text: string;
    action: number;
    /** A deletion by word: the word is found in its turn, in the text as it then is. */
    word?: boolean;
    paste?: boolean;
    /** The source a paste carries beside its text (core/copied_source.ts). */
    source?: string;
    move?: CaretMove;
    /** The page still pending a deletion reaches, asked for before it is made. */
    ask?: Pages;
};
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
    /** Runs each time it ends, all of it landed or what is left kept for recovery. */
    private readonly ended: () => void;
    readonly maxEntries: number;
    constructor(ended = () => {}, capacity = arrayCapacity) {
        this.ended = ended;
        this.maxEntries = Math.min(capacity, arrayCapacity);
    }
    readonly maxBytes = Number.MAX_SAFE_INTEGER;
    private values: (ActionEntry & {
        saved?: { actions: ActionEntry[]; offset: number };
        move?: CaretMove;
        turn?: Turn;
    })[] = [];
    /** A carried caret key has moved the page's caret since the last command: the selection it
     * made, a caret or a range, is the next command's. */
    moved = false;
    /** What comes before the values: an intention that reaches a page still pending, held until
     * every page is exact. */
    private held: Intention | null = null;
    /** The intention taken last had been held: the pages it reaches were asked for already. */
    waited = false;
    /** An edit the page submitted that waits for a reading to end: sent before anything here, and
     * unsent until then. */
    submitted: { text: string; action: number } | null = null;
    private bytes = 0;
    /** Number of presses beyond the one per entry. */
    private extra = 0;
    /** Begun and not yet ended: what is typed on the page comes here. */
    open = false;
    /** A command has its turn: it acts for itself, as if nothing typed waited, and what is typed
     * meanwhile waits for its end. */
    commanding = false;
    document = '';
    revision = '';
    recovery = '';
    recoveryActions: ActionEntry[] = [];
    /** What a Save left out while the engine might still answer it, in `document`. */
    private notYet: { text: string; keys: boolean; document: string } | null = null;
    /** Whether what is typed waits to land: a command, a render or a panel waits for it. */
    get active() {
        return this.open && !this.commanding;
    }
    begin(document: string, revision: string, moving = false) {
        if (this.open || this.values.length || (!moving && this.kept)) return false;
        this.open = true;
        this.waited = false;
        this.document = document;
        this.revision = revision;
        return true;
    }
    append(text: string) {
        return this.appendText(text, false);
    }
    appendPaste(text: string, source = '') {
        return this.appendText(text, true, source);
    }
    // Shift+Enter: a line break, a command of its own as a paste is.
    appendBreak() {
        return this.appendText('\n', true);
    }
    private appendText(text: string, paste: boolean, source = '') {
        if (
            !this.open ||
            this.kept ||
            !(text.length || source) ||
            !text.isWellFormed() ||
            (paste ? /[\x00-\x08\x0b-\x1f\x7f]/ : /[\r\n\0]/).test(text)
        )
            return false;
        const bytes = new TextEncoder().encode(text).length;
        if (this.values.length === this.maxEntries || bytes > this.maxBytes - this.bytes)
            return false;
        this.values.push({ text, bytes, action: 0, paste, ...(source ? { source } : {}) });
        this.bytes += bytes;
        return true;
    }
    appendMove(move: CaretMove) {
        if (
            !this.open ||
            !(
                CARET_KEYS.includes(move?.key) ||
                (move?.key === 'a' && move.unit) ||
                (move?.key === 'press' && move.press)
            ) ||
            (move.key.startsWith('Page') && move.unit)
        )
            return false;
        // Only the last press counts: it undoes the presses and the caret keys before it, down to
        // what is typed there; extending with Shift, it undoes only one that did. The text menu's
        // undoes none: it leaves the selection they make where it falls on it.
        const last = () => this.values.at(-1)?.move;
        if (move.press && !move.menu) {
            if (!move.shift) while (last()) this.values.pop();
            else if (last()?.press && last()!.shift) this.values.pop();
            if (!move.shift && !this.values.length && this.held?.move) this.held = null;
        }
        if (this.values.length === this.maxEntries) return false;
        this.values.push({
            text: '',
            bytes: 0,
            action: 0,
            move: {
                key: move.key,
                shift: !!move.shift,
                unit: !!move.unit,
                ...(move.press ? { press: move.press } : {}),
            },
        });
        return true;
    }
    /** Whether a press is what comes next: it places the caret itself, where none stands. */
    get pressNext() {
        return !!(this.held ?? this.values[0])?.move?.press;
    }
    /** The presses that wait, as the page described them. */
    get presses() {
        return [this.held?.move, ...this.values.map((v) => v.move)].flatMap((m) => m?.press ?? []);
    }
    /** Puts `intention` before everything that waits; false when one is held there already. */
    hold(intention: Intention) {
        if (!this.open || this.held || (!intention.move && this.kept)) return false;
        this.held = intention;
        return true;
    }
    /** Enter 1, Backspace 2 or Delete 3; `word`: the deletion takes a word. */
    appendAction(action: number, word = false) {
        if (!this.open || this.kept || !(word ? [2, 3] : [1, 2, 3]).includes(action)) return false;
        if (!word && extendAction(this.values.at(-1), action)) {
            ++this.extra;
            return true;
        }
        if (this.values.length === this.maxEntries) return false;
        this.values.push({ text: '', action, ...(word ? { word } : {}) });
        return true;
    }
    appendTurn(turn: Turn) {
        if (!this.open || this.kept || this.values.length === this.maxEntries) return false;
        this.values.push({ text: '', bytes: 0, action: 0, turn });
        return true;
    }
    /** Whether a command is the last of what waits. */
    get endsInTurn() {
        return !!this.values.at(-1)?.turn;
    }
    /** The next intention when it is a command, taken. */
    takeTurn() {
        if (!this.open || this.held || !this.values[0]?.turn) return null;
        this.waited = false;
        return this.values.shift()!.turn!;
    }
    /** The next intention when it is a command that joins the one running, taken. */
    takeJoining() {
        return this.values[0]?.turn?.joins ? this.takeTurn() : null;
    }
    // A paste is its own command and no key typed: it names no typing run (EDITOR_APP "Typing
    // and Undo").
    takeCommand(): Intention | null {
        if (!this.open) return null;
        this.waited = !!this.held;
        if (this.held) {
            const held = this.held;
            this.held = null;
            return held;
        }
        if (!this.values.length || this.values[0].turn) return null;
        const first = this.values[0];
        if (first.extra) {
            first.extra--;
            --this.extra;
            return { text: '', action: first.action };
        }
        if (first.action || first.move) {
            this.values.shift();
            delete first.extra;
            return first;
        }
        if (this.values[0].paste) {
            const value = this.values.shift()!;
            this.bytes -= value.bytes!;
            const { text, source } = value;
            return { text, action: 0, paste: true, ...(source ? { source } : {}) };
        }
        let text = '',
            bytes = 0;
        while (
            this.values.length &&
            !this.values[0].action &&
            !this.values[0].paste &&
            !this.values[0].move &&
            !this.values[0].turn &&
            // Typing coalesces into commands of about 64 KiB; one larger value goes alone.
            (!text.length || this.values[0].bytes! <= turnBytes - bytes)
        ) {
            const next = this.values.shift()!;
            text += next.text;
            bytes += next.bytes!;
            this.bytes -= next.bytes!;
        }
        return { text, action: 0 };
    }
    // The next intention's action: 0 text or a caret key, 1 Enter, 2 Backspace, 3 Delete; -1
    // when none.
    nextAction() {
        return this.values.length ? this.values[0].action : -1;
    }
    /** Offer the waiting prefix once. Only a receipt can retire it, even
     * when it reaches recovery while the command is still in flight. */
    offer(intention: Intention) {
        const offered = following(intention, this.values);
        if (!offered) return null;
        const first = this.values[0];
        let settled = false;
        return {
            following: offered,
            accept: (taken: number) => {
                if (settled || !Number.isInteger(taken) || taken < 1 || taken > offered.count)
                    throw Error('Invalid visual input count');
                settled = true;
                if (this.values[0] === first) {
                    const { entries, bytes } = takeInputs(this.values, taken);
                    this.extra -= taken - entries;
                    this.bytes -= bytes;
                } else if (first.saved?.actions === this.recoveryActions) {
                    const { actions, offset } = first.saved;
                    if (actions.length) takeInputs(actions, taken);
                    if (offered.inputs) {
                        let end = offset;
                        for (let i = 0; i < taken; ++i) end += offered.inputs[i].text.length;
                        this.recovery = this.recovery.slice(0, offset) + this.recovery.slice(end);
                    }
                }
            },
        };
    }
    take() {
        return this.takeCommand()?.text || '';
    }
    /** The text typed that waits to land. */
    private get waiting() {
        return (this.held?.text ?? '') + this.values.map((v) => v.text).join('');
    }
    /** What was typed on the page and is not in the source: its text, and whether a deletion or
     * Enter is among it. */
    get unsent() {
        const { submitted, held, values, recoveryActions } = this;
        return {
            text: this.recovery + (submitted?.text ?? '') + this.waiting,
            keys: [submitted, held, ...values, ...recoveryActions].some((v) => v?.action),
        };
    }
    /** What an ended continuation had not sent, until it is dismissed or the document replaced. */
    get kept() {
        const { recovery: text, recoveryActions: actions } = this;
        return text || actions.length ? { text, keys: actions.some((v) => v.action) } : null;
    }
    forgetKept() {
        this.recovery = '';
        this.recoveryActions = [];
        this.notYet = null;
    }
    /** A Save wrote the file without `lacked`, typed text the engine has not answered yet
     * (EDITOR_APP "Application and files"). */
    leftOut(lacked: { text: string; keys: boolean }, document: string) {
        this.notYet = lacked.text || lacked.keys ? { ...lacked, document } : null;
    }
    /** What Problems shows: the text kept, or, after a Save that left typing out while the engine
     * might still answer it, that typing, `notYet` in the document. It goes by itself once
     * nothing typed waits on the session (`unanswered`) or here, or in another document; if the
     * session is lost meanwhile, the text kept takes its place. */
    shown(session: { unanswered: unknown; document: string | undefined }) {
        const kept = this.kept;
        if (kept) {
            this.notYet = null;
            return { ...kept, notYet: false };
        }
        const landed = !session.unanswered && !this.submitted && !this.held && !this.values.length;
        if (this.notYet && (landed || this.notYet.document !== session.document))
            this.notYet = null;
        return this.notYet && { text: this.notYet.text, keys: this.notYet.keys, notYet: true };
    }
    interrupt(uncertain = '') {
        // Cancelling a move made during recovery leaves earlier input intact.
        const offset = uncertain.length + this.recovery.length;
        this.recovery = uncertain + this.recovery + this.waiting;
        // A caret key moves nothing in the text kept, and a command is told it was not run.
        const kept = [
            ...(this.held ? [this.held] : []),
            ...this.values.filter((v) => !v.turn),
        ].filter((v) => !v.move);
        const turns = this.values.flatMap((v) => v.turn ?? []);
        if (kept.length) this.recoveryActions = recoverActions(kept);
        // Keep ownership even when there are no structural keys to list. Dismissing
        // recovery replaces the array, so a late reply cannot touch new input.
        const first = this.values[0];
        if (first && !this.held) first.saved = { actions: this.recoveryActions, offset };
        this.values.length = 0;
        this.held = null;
        this.bytes = this.extra = 0;
        this.open = false;
        this.moved = false;
        for (const turn of turns) turn.dropped();
        this.ended();
        return turns.filter(({ quiet }) => !quiet).length;
    }
    finish() {
        if (this.held || this.values.length) throw Error('Unsent continuation');
        this.open = false;
        this.moved = false;
        this.ended();
    }
    get pending() {
        return this.values.length + this.extra + (this.held ? 1 : 0);
    }
    get pendingBytes() {
        return this.bytes;
    }
}
