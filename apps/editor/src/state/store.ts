// The editor's one read model (docs/EDITOR_APP.md, "One state owner"): plain data in
// typed slices, one writer per slice handed out by the root, and per-slice subscriptions that
// run once per task after the writes of that task. It holds no source bytes, journal, undo stack
// or edit authority; those stay with the session.

type Equal<T> = (a: T, b: T) => boolean;
/** A state of named slices, each a plain object. */
type Slices<S> = { [K in keyof S]: object };

export interface Store<S extends Slices<S>> {
    /** The current state; slices are replaced, never mutated, so references compare. */
    get(): Readonly<S>;
    /** Calls `render` now and after each later task whose writes changed the selected value. */
    watch<T>(select: (state: S) => T, render: (value: T) => void, equal?: Equal<T>): () => void;
    /** Applies several writes as one change: watchers see all of them or none. */
    transaction(run: () => void): void;
}

export interface Writer<T> {
    /** Merges `update` into the slice; a write that changes no field is no change. */
    set(update: Partial<T>): void;
}
type Writers<S extends Slices<S>> = { readonly [K in keyof S]: Writer<S[K]> };

type Watcher<S> = {
    select: (state: S) => unknown;
    render: (value: never) => void;
    last: unknown;
    equal: Equal<unknown>;
};

// The store's watchers and their once-per-task notification.
function createWatchers<S>(read: () => S) {
    const watchers = new Set<Watcher<S>>();
    let depth = 0;
    let queued = false;
    const notify = () => {
        queued = false;
        for (const watcher of [...watchers]) {
            if (!watchers.has(watcher)) continue;
            const next = watcher.select(read());
            if (watcher.equal(watcher.last, next)) continue;
            watcher.last = next;
            (watcher.render as (value: unknown) => void)(next);
        }
    };
    const schedule = () => {
        if (queued || depth) return;
        queued = true;
        queueMicrotask(notify);
    };
    return {
        schedule,
        watch<T>(select: (state: S) => T, render: (value: T) => void, equal: Equal<T>) {
            const watcher: Watcher<S> = {
                select,
                render,
                last: select(read()),
                equal: equal as Equal<unknown>,
            };
            watchers.add(watcher);
            render(watcher.last as T);
            return () => void watchers.delete(watcher);
        },
        transaction(run: () => void) {
            depth++;
            try {
                run();
            } finally {
                depth--;
            }
            schedule();
        },
    };
}

const changes = (before: object, update: object) =>
    Object.entries(update).some(
        ([key, value]) => !Object.is((before as Record<string, unknown>)[key], value),
    );

export function createStore<S extends Slices<S>>(
    initial: S,
): { store: Store<S>; writers: Writers<S> } {
    let state: S = { ...initial };
    const watchers = createWatchers(() => state);
    const writer = <K extends keyof S>(slice: K): Writer<S[K]> => ({
        set(update) {
            if (!changes(state[slice], update)) return;
            state = { ...state, [slice]: { ...state[slice], ...update } };
            watchers.schedule();
        },
    });
    const writers = Object.fromEntries(
        Object.keys(initial).map((slice) => [slice, writer(slice as keyof S)]),
    ) as unknown as Writers<S>;
    const store: Store<S> = {
        get: () => state,
        watch: (select, render, equal = Object.is) => watchers.watch(select, render, equal),
        transaction: (run) => watchers.transaction(run),
    };
    return { store, writers };
}

/** Runs `run` when the selected value changes, not for the value it has now. */
export function onChange<S extends Slices<S>, T>(
    store: Store<S>,
    select: (state: S) => T,
    run: (value: T) => void,
) {
    let first = true;
    return store.watch(select, (value) => {
        if (!first) run(value);
        first = false;
    });
}
