// The text of each problem the worker reports by code: the source pane's marks, Problems, and the
// refusals Open, Restore and Dependencies name. One text per code, from the catalogue litryn
// compile reads (protocol/problems.txt, generated into problem_text.ts). The texts are their own
// chunk, fetched once something first names a problem: a document without one never loads them
// (docs/EDITOR_APP.md, Loading).
import type { Text } from '@codemirror/state';
import type { Problem } from '../protocol';
import { loadPart } from '../state/code_parts';

type Texts = Readonly<Record<number, string>>;

let texts: Texts | undefined;
let loading: Promise<Texts> | undefined;
const redraws = new Set<() => void>();

/** The texts, fetched the first time they are asked for (a failed fetch is fetched again,
 * state/code_parts.ts), and again at the next ask after a fetch that still failed. */
export function loadProblemTexts(): Promise<Texts> {
    return (loading ??= loadPart(() => import('../problem_text')).then(
        (loaded) => {
            texts = loaded.problemTexts;
            const waiting = [...redraws];
            redraws.clear();
            for (const redraw of waiting) redraw();
            return texts;
        },
        (error: unknown) => {
            loading = undefined;
            throw error;
        },
    ));
}

let failed = false;

/** Whether `problems` can be listed now: there are none, their texts are here, or their fetch
 * failed (listed as `Problem N`). Otherwise the texts are fetched and `then` runs once when they
 * settle, so a list is drawn once with its texts rather than drawn again. */
export function problemTextsReady(problems: readonly unknown[] | undefined, then: () => void) {
    if (!problems?.length || texts || failed) return true;
    redraws.add(then);
    loadProblemTexts().catch(() => {
        failed = true;
        const waiting = [...redraws];
        redraws.clear();
        for (const redraw of waiting) redraw();
    });
    return false;
}

/** A problem's text; until the texts are fetched, `Problem N`, fetching them and running `redraw`
 * once they arrive, so what was drawn without them is drawn again with them. */
export function problemName(p: Pick<Problem, 'code'>, redraw?: () => void): string {
    if (texts) return texts[p.code] ?? `Problem ${p.code}`;
    if (redraw) redraws.add(redraw);
    loadProblemTexts().catch(() => undefined); // drawn without them; the next ask fetches again
    return `Problem ${p.code}`;
}

/** A problem's text for a refusal naming it, fetched first where need be; `problem N` for a code
 * the catalogue does not hold, or when the texts cannot be fetched. */
export async function problemText(code: number): Promise<string> {
    const loaded = await loadProblemTexts().catch(() => undefined);
    return loaded?.[code] ?? `problem ${code}`;
}

/** What the source `doc` says of the problems found in it, wherever they are shown. */
export function foundIn(doc: Text) {
    let text: string | undefined;
    return {
        text: () => (text ??= doc.toString()),
        said: (problem: Problem) => problemName(problem),
        line: (at: number) => doc.lineAt(Math.min(at, doc.length)).number,
    };
}
