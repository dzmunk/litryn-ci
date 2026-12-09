// The person's recent actions on the page, kept for Help › Report a Problem (EDITOR_APP "Problem
// reports"): keys, typed and pasted text, presses at caret stops and commands, each by its
// logical target, never by pixels, in the action format tests/editor_actions.mjs replays. The
// log is a bounded ring of two spans, each starting from the acknowledged source it was begun at,
// so a report holds between one and two spans' actions and the exact source they start from.
// Recording an action is a push onto an array: nothing is read from the engine while typing.

/** A caret stop by its logical place: the native target, logical position and side. */
interface Place {
    target: number;
    offset: number;
    after: boolean;
}

type Action =
    | { key: string; with?: string[] }
    | { type: string }
    | { paste: string }
    | { click: Place; count?: number; with?: string[] }
    | { drag: [Place, Place] }
    | { command: string; menu?: string; test?: string; keys?: string };

/** One span of the ring: the document and source it starts from, and what followed. */
interface ActionSpan {
    document: string;
    revision: string;
    /** The acknowledged source at the span's start, base64 as the session holds it. */
    source: string;
    name: string;
    actions: Action[];
}

interface ActionLogDeps {
    /** The acknowledged document: its id, revision, name and source (base64). */
    current(): { document: string; revision: string; name: string; source: string } | null;
    /** Whether every action so far is in the acknowledged source: nothing typed or sent waits. */
    idle(): boolean;
    /** A command's menu and item hooks, and its first key chord, where it has them. */
    command(id: string): { menu?: string; test?: string; keys?: string };
}

export interface ActionLog {
    /** A key the page took itself (no command ran for it). */
    key(event: KeyboardEvent): void;
    /** Text the page committed: typed, or pasted (or composed) when not typed. */
    text(text: string, typed: boolean): void;
    /** A command run by its id, from a menu, a button or a key. */
    command(id: string): void;
    /** The page window `win` begins a press with the primary button. */
    press(win: Window): void;
    /** The spans held, oldest first. */
    spans(): readonly ActionSpan[];
}

// Keys the page acts on itself: caret keys, editing keys, and Ctrl+A, C, X (V arrives as text).
const PAGE_KEYS = new Set([
    'ArrowLeft',
    'ArrowRight',
    'ArrowUp',
    'ArrowDown',
    'Home',
    'End',
    'PageUp',
    'PageDown',
    'Enter',
    'Backspace',
    'Delete',
    'Escape',
]);
// Commands that act on no document: Help's own and the report itself.
const UNRECORDED = /^(help\.|session\.)/;

function modifiers(event: {
    shiftKey: boolean;
    ctrlKey: boolean;
    altKey: boolean;
    metaKey: boolean;
}) {
    const list: string[] = [];
    if (event.shiftKey) list.push('Shift');
    if (event.ctrlKey) list.push('Control');
    if (event.altKey) list.push('Alt');
    if (event.metaKey) list.push('Meta');
    return list;
}

// A stop's place on the page window `win`, or null.
function placeOf(win: Window, id: number): Place | null {
    try {
        const p = win.litrynPreview?.stops.place(id);
        return p ? { target: p.target, offset: p.offset, after: p.after } : null;
    } catch {
        return null;
    }
}

/** The pointerup that ends a press on `win`, read before the page handles it: a range a single
 * press without Shift made is a drag from its anchor; a second or third press of one multiple
 * click counts on the first. */
function pressEnded(win: Window, event: PointerEvent, count: number, ring: ActionSpan[]) {
    const s = win.litrynPreview?.selectionState().nativeSelection ?? null;
    const focus = s ? placeOf(win, s.focus) : null;
    if (!s || !focus) return null;
    const at = placeOf(win, s.anchor);
    if (count === 1 && !event.shiftKey && at && !s.collapsed)
        return { drag: [at, focus] } as Action;
    const last = ring.at(-1)?.actions.at(-1);
    if (count > 1 && last && 'click' in last) {
        last.count = count;
        return null;
    }
    const mods = modifiers(event);
    return {
        click: focus,
        ...(count > 1 ? { count } : {}),
        ...(mods.length ? { with: mods } : {}),
    } as Action;
}

/** Adds `action` to the ring's last span, beginning a span at an idle moment when the document
 * changed or the span is full. */
function record(ring: ActionSpan[], deps: ActionLogDeps, limit: number, action: Action) {
    const current = deps.current();
    if (!current) return;
    let span = ring.at(-1);
    const fresh = !span || span.document !== current.document;
    if (fresh || span!.actions.length >= limit) {
        if (deps.idle()) {
            if (fresh) ring.length = 0;
            span = {
                document: current.document,
                revision: current.revision,
                source: current.source,
                name: current.name,
                actions: [],
            };
            ring.push(span);
            if (ring.length > 2) ring.shift();
        } else if (fresh || span!.actions.length >= 4 * limit) {
            ring.length = 0;
            return;
        }
    }
    const last = span!.actions.at(-1);
    // Typed text joins the text typed just before it, up to a line's worth.
    if ('type' in action && last && 'type' in last && last.type.length < 64)
        last.type += action.type;
    else span!.actions.push(action);
}

/** The ring: `limit` actions a span. A span that has grown four times that without an idle
 * moment to begin the next from ends the log, which starts again at the next idle moment. */
export function createActionLog(deps: ActionLogDeps, limit = 500): ActionLog {
    const ring: ActionSpan[] = [];
    const watched = new WeakSet<Window>();
    const pressed = { time: -1e9, count: 0, win: null as Window | null };
    const push = (action: Action) => record(ring, deps, limit, action);
    return {
        key(event) {
            if (!event.isTrusted || event.isComposing) return;
            const mods = modifiers(event);
            const chord = event.ctrlKey || event.metaKey;
            const letter = event.key.toLowerCase();
            if (PAGE_KEYS.has(event.key) || (chord && ['a', 'c', 'x'].includes(letter)))
                push({
                    key: PAGE_KEYS.has(event.key) ? event.key : letter,
                    ...(mods.length ? { with: mods } : {}),
                });
        },
        text(text, typed) {
            if (text) push(typed ? { type: text } : { paste: text });
        },
        command(id) {
            if (!UNRECORDED.test(id)) push({ command: id, ...deps.command(id) });
        },
        press(win) {
            // The page reports each press as it begins (the caret placed); it ends at the
            // window's next pointerup.
            const now = performance.now();
            pressed.count = now - pressed.time < 500 ? Math.min(3, pressed.count + 1) : 1;
            pressed.time = now;
            pressed.win = win;
            if (watched.has(win)) return;
            watched.add(win);
            win.addEventListener(
                'pointerup',
                (event) => {
                    if (event.button !== 0 || !event.isTrusted || pressed.win !== win) return;
                    pressed.win = null;
                    const action = pressEnded(win, event, pressed.count, ring);
                    if (action) push(action);
                },
                { capture: true },
            );
        },
        spans: () => ring,
    };
}
