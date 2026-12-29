// The Problems list and the Diagnostics line select, each drawn again only for what it shows: a
// key typed where neither changes touches neither.
import { foundIn, problemTextsReady } from './core/problem_names';
import { say } from './messages/say';
import type { EditorPorts } from './editor_ports';
import type { Problem, Snapshot } from './protocol';
import { problemParts } from './root/problem_parts';
import { make } from './ui/kit/dom';
import type { ProblemActions } from './ui/shell/problem_item';
import './ui/shell/problems_panel.css';

type Ports = Pick<
    EditorPorts,
    | 'view'
    | 'current'
    | 'pending'
    | 'sourceComposition'
    | 'commands'
    | 'revealSource'
    | 'queryFixes'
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
        : current.problems?.length
          ? '' // Its rows follow: never "no problems" beside them.
          : say('editor.no-problems'));

/** What acts on the problems `found` lists, those of Source's text now, a fix or a move changing no
 * later one. */
function acting(ports: Ports, found: Snapshot): ProblemActions {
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
    ports: Ports,
    redraw: () => void,
) {
    let problems = '',
        lines: Line[] = [];
    return {
        /** Shows `current`'s problems, with their rows when `listed` (no edit on its way). */
        show(current: Snapshot, listed: boolean) {
            const words = said(current);
            const all: readonly Problem[] = (listed && current.problems) || [];
            const ready = problemTextsReady(all, redraw);
            const parts = all.length && ready ? problemParts(redraw) : undefined;
            const rows = parts ? all : [];
            // While it has rows, the source they were found in is part of what it shows.
            const source = rows.length ? `${current.document}:${current.revision}` : '';
            const key = JSON.stringify([words, rows, source]);
            if (key !== problems) {
                problems = key;
                list.textContent = words;
                if (parts && rows.length) {
                    const acts = acting(ports, current),
                        items = make('ul', 'problem-item__list');
                    items.append(...rows.map((p) => parts.problemItem(p, acts)));
                    list.append(items);
                }
            }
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
