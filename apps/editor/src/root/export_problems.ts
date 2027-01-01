// The problems the Export dialog shows: those an export asks about, and why an output is not made or
// what it was made with. Each stands as the Problems list shows it (ui/shell/problem_item.ts), with
// Show in Source, which closes the dialog.
import { foundIn, loadProblemTexts } from '../core/problem_names';
import type { EditorPorts } from '../editor_ports';
import type { Problem } from '../protocol';
import type { ListActions, ProblemList } from '../ui/shell/problem_list';
import { loadProblemParts } from './problem_parts';

export interface ProblemRows {
    ports: Pick<EditorPorts, 'view' | 'current' | 'revealSource' | 'queryProblems'>;
    /** The document and revision that stand: Show in Source acts while they do. */
    source(): string;
    close(): void;
}

/** The part that shows problems, and their texts. */
async function parts() {
    const [loaded] = await Promise.all([loadProblemParts(), loadProblemTexts()]);
    return loaded;
}

/** What acts on the problems found in the source that stands now. */
function acting(at: ProblemRows): ListActions {
    const { ports } = at,
        reported = at.source(),
        found = ports.current!;
    return {
        ...foundIn(ports.view.state.doc),
        current: () => reported === at.source(),
        show({ from, to }) {
            at.close();
            ports.revealSource(from, to);
        },
        details: (problems) => ports.queryProblems(problems, found),
    };
}

/** What lists problems in `host`, which `scroller` scrolls, once the part that shows them has
 * loaded; null where it cannot. What lists them is done once those in view are drawn, and marks
 * `host` as listing until then (export.css). */
export function problemLister(at: ProblemRows, host: HTMLElement, scroller: HTMLElement) {
    let list: ProblemList | undefined;
    return async () => {
        const loaded = await parts().catch(() => null);
        if (!loaded) return null;
        const shown = (list ??= new loaded.ProblemList(host, scroller));
        return async (listed: readonly Problem[]) => {
            host.dataset.listing = '';
            await shown.show(listed, acting(at));
            delete host.dataset.listing;
        };
    };
}

/** A row for each of `reasons` (OUTPUT "PDF/X-4", LANGUAGE "Fonts"): at the command it is about, or
 * of the whole document; `stands`, what stands in its place, for one that keeps an output from being
 * made. */
export async function reasonRows(
    at: ProblemRows,
    reasons: readonly {
        code: number;
        from: number | null;
        to: number | null;
        version?: string;
    }[],
    stands?: 'export',
) {
    const { problemItem } = await parts(),
        { doc } = at.ports.view.state,
        acts = acting(at);
    return reasons.map(({ code, from, to, version }) => {
        const details = { note: version && `ICC version ${version}`, stands };
        if (from === null || to === null)
            return problemItem({ code, from: null, to: null }, details, acts);
        const command = doc.sliceString(from, from + 1) === '\\' ? from : undefined;
        return problemItem({ code, from, to }, { ...details, command }, acts);
    });
}
