// A row of the Problems list: the problem, which selects its bytes in Source, and the quick fixes
// it offers (edits/problem_fixes.ts), each one Undo step: a name that names nothing offers the
// close names `litryn compile` suggests, and an object standing wholly off its page Bring onto
// Page (edits/on_page.ts). Until the fixes and notes are fetched (edits/problem_help.ts)
// a row says its problem alone, and the list is drawn again when they arrive. A warning never blocks output
// (LANGUAGE §12) and is shown apart from errors.
import './problem_row.css';
import { EditorView } from '@codemirror/view';
import type { DeclaredCommand } from '../../edits/command_schema';
import { problemHelp } from '../../edits/problem_help';
import { OFF_PAGE } from '../../edits/problem_codes';
import type { Problem } from '../../protocol';

interface ProblemRowPorts {
    /** Source, whose text the problems were found in. */
    readonly view: EditorView;
    /** Whether Source is changing still (pending input, composition): rows then act on nothing. */
    busy(): boolean;
    /** Opens Source with the keyboard. */
    showSource(): void;
    /** The commands the document and its libraries declare, for close names; none until the
     * list is drawn again with them. */
    declared(): readonly DeclaredCommand[];
    /** Draws the list again. */
    redraw(): void;
    /** Moves the page's own object whose call starts at `from` back onto its page. */
    ontoPage?(from: number): void;
}

/** The row for `problem`, read `said`. */
export function problemRow(problem: Problem, said: string, ports: ProblemRowPorts) {
    const { view } = ports;
    const text = view.state.doc.toString();
    const act = {
        select() {
            if (ports.busy() || problem.to > view.state.doc.length) return;
            ports.showSource();
            const effects = EditorView.scrollIntoView(problem.from, { y: 'center' });
            view.dispatch({ selection: { anchor: problem.from, head: problem.to }, effects });
            view.focus();
        },
        // A fix changes the source it was made for, never a later one.
        fix(changes: { from: number; to: number; insert: string }, caret: number) {
            if (ports.busy() || view.state.doc.toString() !== text) return;
            view.dispatch({ changes, selection: { anchor: caret }, userEvent: 'input.fix' });
        },
    };
    const warning = problem.code >= 4000;
    const button = document.createElement('button');
    button.dataset.severity = warning ? 'warning' : 'error';
    const help = problemHelp(ports.redraw);
    const note = help?.problemNote(text, problem, ports.declared()) ?? '';
    button.textContent = `${warning ? 'Warning: ' : ''}${said}${note ? `; ${note}` : ''} · source position ${problem.from}`;
    button.addEventListener('click', act.select);
    const fixes = (help?.problemFixes(text, problem, ports.declared()) ?? []).map((fix) => {
        const b = document.createElement('button');
        b.className = 'problem-row__fix';
        b.dataset.test = 'problems.fix';
        b.dataset.testKey = fix.kind;
        b.textContent = fix.label;
        b.addEventListener('click', () => act.fix(fix.change, fix.caret));
        return b;
    });
    if (problem.code === OFF_PAGE && ports.ontoPage) {
        const b = document.createElement('button');
        b.className = 'problem-row__fix';
        b.dataset.test = 'problems.fix';
        b.dataset.testKey = 'onto-page';
        b.textContent = 'Bring onto Page';
        b.title = 'Move it the least way that puts it whole on its page: one Undo step';
        // Made for this source: a later one shows the list anew.
        b.addEventListener('click', () => {
            if (view.state.doc.toString() === text) ports.ontoPage!(problem.from);
        });
        fixes.push(b);
    }
    return [button, ...fixes];
}
