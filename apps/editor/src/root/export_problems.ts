// The problems the Export dialog shows: those an export asks about, and why an output is not made or
// what it was made with. Each stands as the Problems list shows it (ui/shell/problem_item.ts), with
// Show in Source, which closes the dialog.
import { foundIn, loadProblemTexts } from '../core/problem_names';
import type { EditorPorts } from '../editor_ports';
import type { ShownProblem } from '../ui/shell/problem_item';
import { loadProblemParts } from './problem_parts';

export interface ProblemRows {
    ports: Pick<EditorPorts, 'view' | 'revealSource' | 'declared'>;
    /** The document and revision that stand: Show in Source acts while they do. */
    source(): string;
    close(): void;
}

/** A row for each problem `listed`. */
export async function problemRows(at: ProblemRows, listed: readonly ShownProblem[]) {
    const [{ problemItem }] = await Promise.all([loadProblemParts(), loadProblemTexts()]);
    const reported = at.source();
    const acts = {
        ...foundIn(at.ports.view.state.doc),
        declared: at.ports.declared(() => {}),
        current: () => reported === at.source(),
        show: ({ from, to }: { from: number; to: number }) => {
            at.close();
            at.ports.revealSource(from, to);
        },
    };
    return listed.map((problem) => problemItem(problem, acts));
}

/** A row for each of `reasons` (OUTPUT "PDF/X-4", LANGUAGE "Fonts"): at the command it is about, or
 * of the whole document; `stands`, what stands in its place, for one that keeps an output from being
 * made. */
export function reasonRows(
    at: ProblemRows,
    reasons: readonly {
        code: number;
        from: number | null;
        to: number | null;
        version?: string;
    }[],
    stands?: 'export',
) {
    const { doc } = at.ports.view.state;
    return problemRows(
        at,
        reasons.map(({ code, from, to, version }) => {
            const note = version && `ICC version ${version}`;
            if (from === null || to === null) return { code, from: null, to: null, note, stands };
            const command = doc.sliceString(from, from + 1) === '\\' ? from : undefined;
            return { code, from, to, command, note, stands };
        }),
    );
}
