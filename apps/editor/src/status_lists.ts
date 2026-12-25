// The Problems list and the Diagnostics line select, each drawn again only for what it shows: a
// key typed where neither changes touches neither.
import { problemName, problemTextsReady } from './core/problem_names';
import { problemHelp } from './edits/problem_help';
import { say } from './messages/say';
import type { Snapshot } from './protocol';
import { problemRow } from './ui/shell/problem_row';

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

/** The two lists, `list` and `select`; `ports` are the problem rows', whose `redraw` draws the
 * status again. */
export function statusLists(
    list: HTMLElement,
    select: HTMLSelectElement,
    ports: Parameters<typeof problemRow>[2],
) {
    let problems = '',
        lines: Line[] = [];
    return {
        /** Shows `current`'s problems, with their rows when `listed` (no edit on its way). */
        show(current: Snapshot, listed: boolean) {
            const words = said(current);
            const ready = problemTextsReady(current.problems, ports.redraw);
            const rows = listed && ready ? current.problems || [] : [];
            // While it has rows, what their notes and fixes are made from is part of what it
            // shows: the source, the help once loaded and the commands the document declares.
            const key = JSON.stringify([
                words,
                rows,
                rows.map((p) => problemName(p)),
                rows.length
                    ? [`${current.document}:${current.revision}`, !!problemHelp(), ports.declared()]
                    : '',
            ]);
            if (key !== problems) {
                problems = key;
                list.textContent = words;
                for (const p of rows) list.append(...problemRow(p, problemName(p), ports));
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
