// A loaded document's caret (EDITOR_APP "The caret"): once a document's first page is ready the
// caret is in it, as Word's is, so typing needs no click. A document this tab had open before
// goes back to where its caret last rested, when its text is still the text that place was
// taken in (the same length and SHA-256); any other, or one whose place no longer resolves,
// starts at its first editable text; one with none has no caret. The keyboard comes to the page
// once, with that first page, unless the person pressed or tabbed elsewhere while it loaded, a
// dialog is open, a field holds the keyboard, or the device is touch only (the caret shows and
// the on-screen keyboard stays down). The keyboard comes before a place it goes back to is found,
// which has its turn among what is typed: that waits for the caret there.
//
// Where the caret rested is asked of the worker when typing rests or a caret the person placed
// stays half a second (op 13, as Show on Page maps), again on the page that replaces the one it was
// asked on, and kept in this tab's storage when the tab is hidden or left and before another document
// replaces this one, never while typing.
import type { NativePreview } from '../native_bridge';
import type { Snapshot } from '../protocol';
import { sha256 } from '../sha256';

/** Where a caret rested: UTF-16 offsets in the source text of that length and SHA-256. */
type Rested = { length: number; sha256: string; from: number; to: number };

/** At most this many documents' places are kept, the most recent first. */
const KEPT = 16;
const KEY = 'litryn-carets';
/** How long, in milliseconds, a caret the person placed stays before its place is asked. */
const SETTLE = 500;

interface LoadCaretDeps {
    current(): Snapshot | null;
    /** The source as Source shows it, in whose UTF-16 offsets the worker maps places. */
    text(): string;
    /** Its length, read without building it. */
    length(): number;
    /** The page's caret or selection `target` (`commandSelection`) as a source range, or null. */
    sourceOf(
        target: string[],
        document: string,
        revision: string,
    ): Promise<{ from: number; to: number } | null>;
    /** The source range as the page's stops: op 13's reveal; the page it stands on where that
     * page is pending; null where it has none. */
    pageOf(
        from: number,
        to: number,
        document: string,
        revision: string,
    ): Promise<string[] | number | null>;
    /** That page of the shown publication exact, the session idle. */
    askPage(page: number): Promise<void>;
    /** The page is the pane the keyboard is in: a caret placed with the keyboard. */
    takePage(): void;
    /** The page takes the keyboard with no caret in it yet: what is typed goes to the editor. */
    takeKeys(): void;
    /** Runs `find` in its turn among what is typed and given (core/visual_turns.ts): what comes
     * after it waits until it ends. */
    inTurn(find: () => Promise<void>): Promise<unknown>;
    /** The page's window, while one is shown. */
    page(): Window | null;
    onRest(listener: () => void): void;
    /** Whether typing goes on, whose rest is still to come. */
    typing(): boolean;
    /** This tab's storage, or null. */
    readonly storage: Storage | null;
    /** The editor's document: its focus and the person's presses. */
    readonly host: Document;
    /** Whether a dialog is open. */
    dialogOpen(): boolean;
}

export interface LoadCaret {
    /** Another document begins to load: where this one's caret rested is kept first. */
    begin(): void;
    /** A publication of the current document was adopted (`win`): with its first, the caret. */
    place(win: Window): void;
    /** The person placed the page's caret: where it rests is asked once it stays a moment. */
    moved(): void;
}

/** What the person does once: `done` whether they have, `wait` until they do. */
interface Deed {
    done: boolean;
    readonly wait: Promise<void>;
    do(): void;
}
function deed(): Deed {
    let ended = () => {};
    const wait = new Promise<void>((resolve) => (ended = resolve));
    const it: Deed = { done: false, wait, do: () => ((it.done = true), ended()) };
    return it;
}

interface State {
    /** The document whose caret was placed: each document's once. */
    placed: string | null;
    /** The person pressed, or tabbed, since the document began to load. */
    interacted: boolean;
    /** The last place the worker mapped, with the revision it was mapped at. */
    rested: { document: string; revision: string; from: number; to: number } | null;
    hashed: { document: string; revision: string; sha256: string } | null;
    asking: boolean;
    again: boolean;
    /** The caret at rest whose place is still to be told; null once it is. */
    owed: string | null;
    /** The pause after the person's last caret move, before its place is asked. */
    pause: ReturnType<typeof setTimeout> | null;
    /** The person placed the page's caret since the document's first page showed. */
    moved: Deed;
    /** They took the keyboard elsewhere than to the page since. */
    left: Deed;
    /** This placement sets the page's caret now: no move of the person's. */
    placing: boolean;
    /** A kept place is being found: it stays the one kept until the caret stands. */
    restoring: boolean;
}

function hex(bytes: Uint8Array) {
    return Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join('');
}

async function digest(text: string) {
    const bytes = new TextEncoder().encode(text);
    const subtle = globalThis.crypto?.subtle;
    return hex(subtle ? new Uint8Array(await subtle.digest('SHA-256', bytes)) : sha256(bytes));
}

function read(storage: Storage | null): Rested[] {
    try {
        const kept: unknown = JSON.parse(storage?.getItem(KEY) ?? '[]');
        return Array.isArray(kept)
            ? kept.filter(
                  (e): e is Rested =>
                      !!e &&
                      typeof e.sha256 === 'string' &&
                      [e.length, e.from, e.to].every(Number.isSafeInteger),
              )
            : [];
    } catch {
        return [];
    }
}

/** The page's selection, as a key that changes when the person moves it. */

export function createLoadCaret(deps: LoadCaretDeps): LoadCaret {
    const s: State = {
        placed: null,
        interacted: false,
        rested: null,
        hashed: null,
        asking: false,
        again: false,
        owed: null,
        pause: null,
        moved: deed(),
        left: deed(),
        placing: false,
        restoring: false,
    };
    deps.host.addEventListener('pointerdown', (e) => (s.interacted ||= e.isTrusted), true);
    deps.host.addEventListener(
        'keydown',
        (e) => (s.interacted ||= e.isTrusted && e.key === 'Tab'),
        true,
    );
    deps.host.addEventListener(
        'focusin',
        (e) => e.target !== deps.page()?.frameElement && s.left.do(),
        true,
    );
    deps.host.addEventListener('visibilitychange', () => {
        if (deps.host.visibilityState === 'hidden') keep(deps, s);
    });
    deps.host.defaultView?.addEventListener('pagehide', () => keep(deps, s));
    deps.onRest(() => void record(deps, s));
    return {
        begin() {
            keep(deps, s);
            s.owed = null;
            s.interacted = false;
        },
        place(win) {
            const p = win.litrynPreview;
            const current = deps.current();
            if (!p?.isActive() || !current) return;
            if (s.placed === current.document) return askAgain(deps, s);
            s.placed = current.document;
            s.moved = deed();
            s.left = deed();
            placeFirst(deps, s, p, current);
        },
        moved() {
            if (s.placing) return;
            s.moved.do();
            if (s.pause !== null) clearTimeout(s.pause);
            s.pause = setTimeout(() => {
                s.pause = null;
                void record(deps, s);
            }, SETTLE);
        },
    };
}

/** Whether the keyboard may come to the page now: nothing else has it or asked for it. */
function mayTake(deps: LoadCaretDeps, s: State) {
    const { host } = deps;
    const active = host.activeElement;
    // A form field (the document's name, a search) keeps it; Source's caret gives it up, as
    // every document opens on its canvas.
    const field = !!active && /^(INPUT|TEXTAREA|SELECT)$/.test(active.tagName);
    const touch = host.defaultView?.matchMedia?.('(hover: none) and (pointer: coarse)').matches;
    return !s.interacted && !field && !touch && !deps.dialogOpen();
}

/** The first page's caret: at a kept place that resolves, else at the start of the text. While the
 * place is found what is typed on the page waits for it, unless the keyboard goes elsewhere. */
function placeFirst(deps: LoadCaretDeps, s: State, p: NativePreview, current: Snapshot) {
    deps.page()?.litrynView?.act();
    const take = mayTake(deps, s);
    const length = deps.length();
    const kept = read(deps.storage).filter((e) => e.length === length);
    if (!kept.length) return void placing(deps, s, take, () => p.focusOwner(p.publication, take));
    if (take) deps.takeKeys();
    const find = () => restore(deps, s, current, kept, take);
    void deps.inTurn(() => Promise.race([find(), s.left.wait]));
}

/** The caret at the start of the page's text, unless the person placed one meanwhile; the
 * keyboard with it if nothing else took it meanwhile either. */
function atStart(deps: LoadCaretDeps, s: State, take: boolean) {
    const page = deps.page()?.litrynPreview;
    if (!page?.isActive() || s.moved.done) return;
    const taking = take && mayTake(deps, s);
    placing(deps, s, taking, () => page.focusOwner(page.publication, taking));
}

async function restore(
    deps: LoadCaretDeps,
    s: State,
    current: Snapshot,
    kept: Rested[],
    take: boolean,
) {
    const sha = await digest(deps.text());
    const now = deps.current();
    if (now?.document !== current.document || now.revision !== current.revision)
        return atStart(deps, s, take);
    s.hashed = { document: current.document, revision: current.revision, sha256: sha };
    const at = kept.find((e) => e.sha256 === sha);
    if (!at) return atStart(deps, s, take);
    s.restoring = true;
    try {
        const first = await reveal(deps, s, current, at, take);
        if (first === true) return;
        // Its place may stand on a page still pending: no caret stands until the page the reply
        // names is exact, or the person places one.
        if (!s.moved.done && typeof first === 'number') {
            await Promise.race([deps.askPage(first).catch(() => {}), s.moved.wait]);
            if ((await reveal(deps, s, current, at, take)) === true) return;
        }
        atStart(deps, s, take);
    } finally {
        s.restoring = false;
    }
}

/** Shows the kept place, unless the person placed a caret meanwhile; false where the page shown
 * has no place for it, the page's number where its page is pending. */
async function reveal(deps: LoadCaretDeps, s: State, loaded: Snapshot, at: Rested, take: boolean) {
    const current = deps.current();
    if (current?.document !== loaded.document || s.moved.done) return true;
    if (current.revision !== loaded.revision) return false;
    const place = await deps
        .pageOf(at.from, at.to, current.document, current.revision)
        .catch(() => null);
    if (s.moved.done || deps.current()?.document !== loaded.document) return true;
    if (typeof place === 'number') return place;
    const page = deps.page()?.litrynPreview;
    if (!place || !page?.isActive() || page.identity.publication !== place[4]) return false;
    const [story, anchor, focus] = place.slice(7) as [string, string, string];
    const taking = take && mayTake(deps, s);
    return placing(deps, s, taking, () =>
        page.revealSelection(page.publication, story, anchor, focus, taking),
    );
}

/** Runs `set`, which sets the page's caret: the move is the placement's, not the person's. A
 * caret it placed with the keyboard (`take`) makes the page the pane the keyboard is in. */
function placing<T>(deps: LoadCaretDeps, s: State, take: boolean, set: () => T): T {
    s.placing = true;
    try {
        const placed = set();
        if (take && placed === true) deps.takePage();
        return placed;
    } finally {
        s.placing = false;
    }
}

/** The page's caret or selection, as the worker is asked of it; null while the page shows none. */
function caretOf(deps: LoadCaretDeps) {
    const p = deps.page()?.litrynPreview;
    return p?.commandSelection(p.publication) ?? null;
}

/** Asks where the page's caret rests, once typing rests or a caret the person placed stays. */
async function record(deps: LoadCaretDeps, s: State) {
    if (s.asking) return void (s.again = true);
    const current = deps.current();
    if (!current || s.placed !== current.document || s.restoring) return;
    const target = caretOf(deps);
    s.owed = String(target);
    if (!target) return;
    const { document, revision } = current;
    s.asking = true;
    try {
        const at = await deps.sourceOf(target, document, revision);
        if (at) {
            s.rested = { document, revision, ...at };
            s.owed = null;
        }
    } catch {
        /* Unmapped: the place kept before stands. */
    } finally {
        s.asking = false;
    }
    if (!s.again) return askAgain(deps, s);
    s.again = false;
    void record(deps, s);
}

/** The page a caret was asked of, or was to be, may be replaced meanwhile, as pages still pending
 * come: the worker then tells no place for it, and is asked again of the page that shows it now. */
function askAgain(deps: LoadCaretDeps, s: State) {
    if (s.owed === null || deps.typing() || String(caretOf(deps)) === s.owed) return;
    void record(deps, s);
}

/** Keeps where the caret rested in this tab's storage, if it is the current text's. */
function keep(deps: LoadCaretDeps, s: State) {
    const current = deps.current();
    const r = s.rested;
    if (!r || !current || !deps.storage) return;
    if (r.document !== current.document || r.revision !== current.revision) return;
    const text = deps.text();
    const h = s.hashed;
    const sha =
        h?.document === r.document && h.revision === r.revision
            ? h.sha256
            : hex(sha256(new TextEncoder().encode(text)));
    s.hashed = { document: r.document, revision: r.revision, sha256: sha };
    const entry: Rested = { length: text.length, sha256: sha, from: r.from, to: r.to };
    const others = read(deps.storage).filter((e) => e.sha256 !== sha);
    try {
        deps.storage.setItem(KEY, JSON.stringify([entry, ...others].slice(0, KEPT)));
    } catch {
        /* A full or refused storage keeps what it had. */
    }
}
