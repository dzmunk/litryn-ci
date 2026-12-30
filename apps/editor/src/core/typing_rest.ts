// The editor's one typing-rest signal (EDITOR_APP "The caret"): a key typed in Source or
// on the page marks the editor typing, and TYPING_REST_MS after the last key it rests; a caret
// move (an arrow key, a press on the page, a click or selection in Source) rests at once. What
// waits for typing to pause follows this signal alone, through `typing`, `onRest` and `rested`, so
// it all settles together: Properties reads the caret's paragraph again, the caret (on the page and
// in Source) blinks again from its shown phase, the problem marks at the caret are drawn, and
// Problems lists the text's problems, with the notes and fixes of those in view. The root services
// create the one instance (`Parts.rest`); nothing else keeps a rest of its own but a pinch, whose
// gesture rest is shorter.

/** How long after the last key typing rests, in milliseconds. */
export const TYPING_REST_MS = 400;

/** What a key does to the caret: types text, deletes, or moves it. */
export type TypedKind = 'insert' | 'delete' | 'move';

export interface TypingRest {
    /** A key the person pressed; a move rests at once. */
    typed(kind: TypedKind): void;
    /** A command has set the text's paragraph since the last key: it is read at once. */
    commanded(): void;
    /** When the last key was typed (performance.now()), 0 before any or since a command. */
    readonly typedAt: number;
    readonly typing: boolean;
    /** Calls `listener` each time typing rests; returns its removal. */
    onRest(listener: () => void): () => void;
    /** Resolves once typing rests, at once where nobody types. */
    rested(): Promise<void>;
}

interface RestDeps {
    /** The editor's root element: `data-typing` while typing, which Source's caret reads. */
    root(): HTMLElement;
    /** The page's window, whose caret layer (app/native_caret.js) is told of each key and rest. */
    page(): Window | null;
}

export function createTypingRest(deps: RestDeps): TypingRest {
    let typedAt = 0,
        timer: ReturnType<typeof setTimeout> | null = null;
    const listeners = new Set<() => void>();
    const onRest = (listener: () => void) => {
        listeners.add(listener);
        return () => listeners.delete(listener);
    };
    const rest = () => {
        timer = null;
        delete deps.root().dataset.typing;
        deps.page()?.litrynCaret?.rested();
        for (const listener of [...listeners]) listener();
    };
    return {
        typed(kind) {
            deps.page()?.litrynCaret?.typed(kind);
            if (timer) clearTimeout(timer);
            if (kind === 'move') {
                if (timer || deps.root().dataset.typing) rest();
                return;
            }
            typedAt = performance.now();
            if (deps.root().dataset.typing === undefined) deps.root().dataset.typing = '';
            timer = setTimeout(rest, TYPING_REST_MS);
        },
        commanded: () => void (typedAt = 0),
        get typedAt() {
            return typedAt;
        },
        get typing() {
            return timer !== null;
        },
        onRest,
        rested: () =>
            new Promise((done) => {
                if (!timer) return done();
                const remove = onRest(() => {
                    remove();
                    done();
                });
            }),
    };
}
