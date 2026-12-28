// A problem as the editor shows it in the Problems list, beside its mark on the page and in
// Export's question alike (LANGUAGE "Problems and their stand-ins"): the object it is about and
// its line in Source, what is wrong and how it is put right, what the pages show in its place
// until then, and what acts on it: Show in Source, its quick fixes (edits/problem_fixes.ts) and,
// for an object wholly off its page, Bring onto Page (edits/on_page.ts), each one Undo step. A
// warning says that it is one: it never holds back output (LANGUAGE §12).
import type { DeclaredCommand } from '../../edits/command_schema';
import { OFF_PAGE } from '../../edits/problem_codes';
import { type ProblemFix, problemFixes, problemNote } from '../../edits/problem_fixes';
import { problemObject, problemSource } from '../../edits/problem_object';
import { type MessageKey, say } from '../../messages/say';
import type { Problem, StandIn } from '../../protocol';
import { adoptSheet } from '../kit/adopt_sheet';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import css from './problem_item.css?text';

adoptSheet(css);

/** A problem to show: one of the whole document, as an export's refusal, has no place in it. */
export type ShownProblem = Problem | (Omit<Problem, 'from' | 'to'> & { from: null; to: null });

/** The source problems were found in, and what acts on them there. */
export interface ProblemActions {
    readonly text: string;
    /** The commands the document and its libraries declare, for close names. */
    readonly declared: readonly DeclaredCommand[];
    /** What is wrong with it, by its code. */
    said(problem: Pick<Problem, 'code'>): string;
    /** The line a place in the source is on, the first one 1. */
    line(at: number): number;
    /** Whether the source is still that one, with nothing on its way: else nothing acts. */
    current(): boolean;
    /** Shows the problem's source in Source. */
    show(problem: Problem): void;
    /** Makes a fix's change; with none, no fix is offered. */
    fix?(fix: ProblemFix): void;
    /** Moves the page's own object whose call starts at `from` back onto its page. */
    ontoPage?(from: number): void;
}

/** What the pages show in a problem's place, by its class. */
const STANDS: Readonly<Record<StandIn, MessageKey>> = {
    text: 'problems.stands-text',
    closed: 'problems.stands-closed',
    option: 'problems.stands-option',
    declaration: 'problems.stands-declaration',
    object: 'problems.stands-object',
    file: 'problems.stands-file',
    layout: 'problems.stands-layout',
    reference: 'problems.stands-reference',
    export: 'problems.stands-export',
    document: 'problems.stands-document',
};

/** The object, the source in error where that says more, and the line. */
function about(problem: ShownProblem, object: string, acts: ProblemActions) {
    const line = make('p', 'problem-item__about');
    if (problem.code >= 4000) line.append(make('span', 'problem-item__warning', 'Warning'), ' ');
    line.append(make('strong', 'problem-item__object', object));
    if (problem.from === null) return line;
    const source = problemSource(acts.text, problem);
    if (source) line.append(' ', make('code', 'problem-item__source', source));
    line.append(' ', make('span', 'problem-item__line', `Line ${acts.line(problem.from)}`));
    return line;
}

function actions(problem: Problem, acts: ProblemActions) {
    const row = make('div', 'problem-item__actions');
    const { fix, ontoPage } = acts;
    const once = (act: () => void) => () => {
        if (acts.current()) act();
    };
    const add = (made: HTMLElement, key: string) => {
        made.dataset.testKey = key;
        row.append(made);
    };
    row.append(
        button({
            label: 'Show in Source',
            test: 'problem.show',
            onClick: once(() => acts.show(problem)),
        }),
    );
    for (const offered of fix ? problemFixes(acts.text, problem, acts.declared) : [])
        add(
            button({
                label: offered.label,
                test: 'problem.fix',
                onClick: once(() => fix!(offered)),
            }),
            offered.kind,
        );
    if (problem.code === OFF_PAGE && ontoPage)
        add(
            button({
                label: 'Bring onto Page',
                test: 'problem.fix',
                title: 'Move it the least way that puts it whole on its page: one Undo step',
                onClick: once(() => ontoPage(problem.from)),
            }),
            'onto-page',
        );
    return row;
}

/** The item for `problem`. */
export function problemItem(problem: ShownProblem, acts: ProblemActions) {
    const item = make('li', 'problem-item');
    item.dataset.test = 'problem.item';
    item.dataset.code = String(problem.code);
    item.dataset.severity = problem.code >= 4000 ? 'warning' : 'error';
    const placed = problem.from !== null;
    const { command, object } = placed
        ? problemObject(acts.text, problem.command)
        : { command: '', object: 'Document' };
    const note = placed ? problemNote(acts.text, problem, acts.declared) : problem.note;
    const text = make('div', 'problem-item__text');
    text.append(
        about(problem, object, acts),
        make('p', 'problem-item__said', `${acts.said(problem)}${note ? `; ${note}` : ''}.`),
    );
    if (problem.stands) {
        const font = problem.stands === 'file' && command === 'font';
        const stands = say(font ? 'problems.stands-font' : STANDS[problem.stands]);
        text.append(make('p', 'problem-item__stands', stands));
    }
    item.append(text);
    if (placed) item.append(actions(problem, acts));
    return item;
}
