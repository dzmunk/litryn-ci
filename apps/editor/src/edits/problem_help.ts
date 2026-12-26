// The quick fixes a problem offers and the commands an unknown option belongs to
// (edits/problem_fixes.ts, with the name tables it reads) are their own chunk, fetched once a source
// first has a problem: a document without one never loads them (docs/EDITOR_APP.md, Loading). What
// a value's option takes comes with its problem from the worker.
type ProblemHelp = typeof import('./problem_fixes');

let help: ProblemHelp | undefined;
let loading: Promise<ProblemHelp> | undefined;
const redraws = new Set<() => void>();

/** The fixes and notes, fetched the first time they are asked for; a failed fetch is tried again
 * at the next ask. */
export function loadProblemHelp(): Promise<ProblemHelp> {
    return (loading ??= import('./problem_fixes').then(
        (loaded) => {
            help = loaded;
            const waiting = [...redraws];
            redraws.clear();
            for (const redraw of waiting) redraw();
            return loaded;
        },
        (error: unknown) => {
            loading = undefined;
            throw error;
        },
    ));
}

/** The fixes and notes once fetched; until then none, fetching them and running `redraw` once they
 * arrive, so what was drawn without them is drawn again with them. */
export function problemHelp(redraw?: () => void): ProblemHelp | undefined {
    if (help) return help;
    if (redraw) redraws.add(redraw);
    loadProblemHelp().catch(() => undefined); // drawn without them; the next ask fetches again
    return undefined;
}
