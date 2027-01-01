// The Problems list and the Diagnostics line select, each drawn again only for what it shows: a
// key typed where neither changes touches neither, and the problems follow once typing rests.
import { foundIn, problemTextsReady } from './core/problem_names';
import { say } from './messages/say';
import type { EditorPorts } from './editor_ports';
import type { Snapshot } from './protocol';
import { problemParts } from './root/problem_parts';
import { make } from './ui/kit/dom';
import type { ListActions, ProblemList } from './ui/shell/problem_list';
import './ui/shell/problems_panel.css';

export type ListPorts = Pick<
    EditorPorts,
    | 'view'
    | 'current'
    | 'pending'
    | 'sourceComposition'
    | 'commands'
    | 'revealSource'
    | 'queryFixes'
    | 'queryProblems'
    | 'rest'
>;
type Line = { line: number; page: number };

/** Whether the lines laid out are those the line select offers. */
function sameLines(lines: readonly Line[], shown: readonly Line[]) {
    if (lines.length !== shown.length) return false;
    for (let i = 0; i < lines.length; ++i)
        if (lines[i]!.line !== shown[i]!.line || lines[i]!.page !== shown[i]!.page) return false;
    return true;
}

/** What the Problems list says without rows: a refusal, outdated pages, or no problems. */
const said = (current: Snapshot) =>
    current.diagnostic ||
    (current.preview === 'outdated'
        ? say(current.renderStatus === 2 ? 'editor.needs-memory' : 'editor.pages-failed')
        : current.problems.length
          ? '' // Its rows follow: never "no problems" beside them.
          : say('editor.no-problems'));

/** What acts on the problems `found` lists, those of Source's text now, a fix or a move changing no
 * later one. */
function acting(ports: ListPorts, found: Snapshot): ListActions {
    const { view, commands } = ports,
        { doc } = view.state;
    return {
        ...foundIn(doc),
        current: () =>
            view.state.doc === doc &&
            !!ports.current &&
            !ports.pending.length &&
            !ports.sourceComposition,
        show: ({ from, to }) => ports.revealSource(from, to),
        details: (problems) => ports.queryProblems(problems, found),
        fixes: (problems) => ports.queryFixes(problems, found),
        fix: ({ changes, caret }) =>
            view.dispatch({ changes, selection: { anchor: caret }, userEvent: 'input.fix' }),
        ontoPage: (from) => void commands.run('object.onto-page', from, true),
    };
}

/** The two lists, `list` and `select`; `redraw` draws the status again. */
export function statusLists(
    list: HTMLElement,
    select: HTMLSelectElement,
    ports: ListPorts,
    redraw: () => void,
) {
    const words = make('p', 'problems-panel__said'),
        rows = make('div');
    let problems: ProblemList | undefined,
        shown: readonly unknown[] = [],
        lines: Line[] = [],
        resting: Promise<void> | null = null;
    list.replaceChildren(words, rows);
    /** Whether nobody types; else the status is drawn again once that is so. */
    function atRest() {
        if (ports.rest.typing)
            resting ??= ports.rest.rested().then(() => {
                resting = null;
                redraw();
            });
        return !ports.rest.typing;
    }
    /** Lists what is wrong with `current`, once more where the source, its problems or the pages
     * that show them are others than those listed. */
    function listProblems(current: Snapshot) {
        const { problems: all, preview, artifact } = current;
        const found = [all, ports.view.state.doc, preview, artifact?.publication];
        if (found.every((value, i) => value === shown[i])) return;
        // Drawn once, with their texts and the part that shows them.
        const parts = problemTextsReady(all, redraw) && all.length && problemParts(redraw);
        if (all.length && !parts) return;
        shown = found;
        if (parts) problems ??= new parts.ProblemList(rows, list.parentElement!);
        void problems?.show(all, acting(ports, current));
    }
    return {
        /** Shows `current`'s problems once no edit is on its way (`settled`) and typing rests: until
         * then those listed stand. */
        show(current: Snapshot, settled: boolean) {
            const now = said(current);
            if (words.textContent !== now) words.textContent = now;
            if (atRest() && settled) listProblems(current);
            const laid = current.usage.lineDetails;
            if (sameLines(laid, lines)) return;
            lines = laid.map(({ line, page }) => ({ line, page }));
            const selected = select.value;
            select.replaceChildren();
            for (const row of laid) {
                const option = document.createElement('option');
                option.value = String(row.line);
                option.textContent = `Line ${row.line + 1}, page ${row.page + 1}`;
                select.append(option);
            }
            select.value = selected || '0';
            if (select.selectedIndex < 0) select.selectedIndex = 0;
        },
    };
}
