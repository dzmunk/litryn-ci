// The Problems list and the Diagnostics line select, each drawn again only for what it shows: a
// key typed where neither changes touches neither.
import { foundIn, problemTextsReady } from './core/problem_names';
import type { DeclaredCommand } from './edits/command_schema';
import { say } from './messages/say';
import type { EditorPorts } from './editor_ports';
import type { Problem, Snapshot } from './protocol';
import { problemParts } from './root/problem_parts';
import { make } from './ui/kit/dom';
import type { ProblemActions } from './ui/shell/problem_item';
import './ui/shell/problems_panel.css';

type Ports = Pick<
    EditorPorts,
    'view' | 'current' | 'pending' | 'sourceComposition' | 'commands' | 'revealSource' | 'declared'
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

/** What acts on the problems of Source's text now, a fix or a move changing no later one. */
function acting(ports: Ports, declared: readonly DeclaredCommand[]): ProblemActions {
    const { view, commands } = ports,
        { doc } = view.state;
    return {
        ...foundIn(doc),
        declared,
        current: () =>
            view.state.doc === doc &&
            !!ports.current &&
            !ports.pending.length &&
            !ports.sourceComposition,
        show: ({ from, to }) => ports.revealSource(from, to),
        fix: ({ change, caret }) =>
            view.dispatch({
                changes: change,
                selection: { anchor: caret },
                userEvent: 'input.fix',
            }),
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
            // While it has rows, what they are made from is part of what it shows: the source and
            // the commands the document declares.
            const declared = rows.length ? ports.declared(redraw) : [];
            const key = JSON.stringify([
                words,
                rows,
                rows.length ? [`${current.document}:${current.revision}`, declared] : '',
            ]);
            if (key !== problems) {
                problems = key;
                list.textContent = words;
                if (parts && rows.length) {
                    const acts = acting(ports, declared),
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
