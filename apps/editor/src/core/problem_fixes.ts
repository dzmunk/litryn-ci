// What mends a source's problems (LANGUAGE "Problems and their stand-ins"), as the language service
// answers it (app/language_fix.c): each is one change to the source, one Undo step.
import type { PlacedProblem } from '../protocol';

interface Change {
    readonly from: number;
    readonly to: number;
    readonly insert: string;
}

export interface ProblemFix {
    /** What it does, a word or two: a key the views carry (`data-test-key`). */
    readonly kind: string;
    readonly label: string;
    /** In the order they stand in the source. */
    readonly changes: readonly Change[];
    /** Where the caret goes after them. */
    readonly caret: number;
}

/** A place in Source is one of its characters, on line 0 (app/language_service.h). */
interface Place {
    readonly line: 0;
    readonly character: number;
}
/** A CodeAction. */
interface Action {
    readonly title: string;
    readonly kind: string;
    readonly diagnostics: readonly [{ readonly data: number }];
    readonly edit: {
        readonly changes: Readonly<
            Record<string, readonly { range: { start: Place; end: Place }; newText: string }[]>
        >;
    };
}

/** The question `textDocument/codeAction` about `problems`, each known by where it stands among
 * them. */
export const asDiagnostics = (problems: readonly PlacedProblem[]) => ({
    context: {
        diagnostics: problems.map(({ code, from, to }, data) => ({
            range: { start: { line: 0, character: from }, end: { line: 0, character: to } },
            code,
            data,
        })),
    },
});

/** Behind the last of `changes` that touches the problem, or where the problem stands after
 * them. */
function caretAfter(changes: readonly Change[], problem: PlacedProblem) {
    let at = problem.from,
        moved = 0;
    for (const { from, to, insert } of changes) {
        if (from > problem.to) break;
        if (to >= problem.from) at = to;
        moved += insert.length - (to - from);
    }
    return at + moved;
}

/** The fixes of each of `problems` in the answer. One that changes another file of the project is
 * none here: this source's Undo would not take it back. */
export function fixesIn(answer: unknown, problems: readonly PlacedProblem[]): ProblemFix[][] {
    const fixes: ProblemFix[][] = problems.map(() => []);
    for (const { title, kind, diagnostics, edit } of (answer ?? []) as Action[]) {
        const { '': own, ...others } = edit.changes;
        if (!own || Object.keys(others).length) continue;
        const { data } = diagnostics[0],
            changes = own.map(({ range: { start, end }, newText }) => ({
                from: start.character,
                to: end.character,
                insert: newText,
            }));
        fixes[data]!.push({
            kind: kind.replace('quickfix.', ''),
            label: title,
            changes,
            caret: caretAfter(changes, problems[data]!),
        });
    }
    return fixes;
}
