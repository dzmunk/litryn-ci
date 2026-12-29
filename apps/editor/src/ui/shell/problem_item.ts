// A problem as the editor shows it in the Problems list, beside its mark on the page and in
// Export's question alike (LANGUAGE "Problems and their stand-ins"): the object it is about and
// its line in Source, what is wrong and how it is put right, what the pages show in its place
// until then, and what acts on it: Show in Source, for an object wholly off its page Bring onto
// Page (edits/on_page.ts), and its quick fixes (core/problem_fixes.ts), which follow once it is in
// view, each one Undo step. A warning says that it is one: it never holds back output (LANGUAGE
// §12).
import type { ProblemFix } from '../../core/problem_fixes';
import { problemObject, problemSource } from '../../edits/problem_object';
import { type MessageKey, say } from '../../messages/say';
import type { Problem, StandIn } from '../../protocol';
import { adoptSheet } from '../kit/adopt_sheet';
import { button, type ButtonOptions } from '../kit/button';
import { make } from '../kit/dom';
import css from './problem_item.css?text';

adoptSheet(css);

/** A problem to show: one of the whole document, as an export's refusal, has no place in it. */
export type ShownProblem = Problem | (Omit<Problem, 'from' | 'to'> & { from: null; to: null });

/** An object of a page's own standing wholly off it, past its bleed and slug (4000 +
 * LITRYN_PUBLISHING_WARNING_OFF_PAGE): the warning stands at the whole object. */
const OFF_PAGE = 4005;

/** The source problems were found in, and what acts on them there. */
export interface ProblemActions {
    readonly text: string;
    /** What is wrong with it, by its code. */
    said(problem: Pick<Problem, 'code'>): string;
    /** The line a place in the source is on, the first one 1. */
    line(at: number): number;
    /** Whether the source is still that one, with nothing on its way: else nothing acts. */
    current(): boolean;
    /** Shows the problem's source in Source. */
    show(problem: Problem): void;
    /** What mends each of `problems`; with none, no fix is offered. */
    fixes?(problems: readonly Problem[]): Promise<readonly (readonly ProblemFix[])[]>;
    /** Makes a fix's changes. */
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

/** `act`, while the source stands. */
const standing = (acts: ProblemActions, act: () => void) => () => {
    if (acts.current()) act();
};

/** A control that puts a problem right, `key` how. */
function mender(key: string, options: Omit<ButtonOptions, 'test'>) {
    const made = button({ ...options, test: 'problem.fix' });
    made.dataset.testKey = key;
    return made;
}

function actions(problem: Problem, acts: ProblemActions) {
    const row = make('div', 'problem-item__actions');
    const { ontoPage } = acts;
    row.append(
        button({
            label: 'Show in Source',
            test: 'problem.show',
            onClick: standing(acts, () => acts.show(problem)),
        }),
    );
    if (problem.code === OFF_PAGE && ontoPage)
        row.append(
            mender('onto-page', {
                label: 'Bring onto Page',
                title: 'Move it the least way that puts it whole on its page: one Undo step',
                onClick: standing(acts, () => ontoPage(problem.from)),
            }),
        );
    return row;
}

/** A problem shown, and its controls, which its fixes join. */
interface Shown {
    readonly problem: Problem;
    readonly acts: ProblemActions;
    readonly controls: HTMLElement;
}

/** Gives the problems of `shown`, which act by `acts`, their fixes, asked for in one question. */
async function offerFixes(acts: ProblemActions, shown: readonly Shown[]) {
    // Without an answer (the source changes, the host is gone) they stand as they are.
    const all = await acts.fixes!(shown.map(({ problem }) => problem)).catch(() => []);
    all.forEach((fixes, i) =>
        shown[i]!.controls.append(
            ...fixes.map((fix) =>
                mender(fix.kind, {
                    label: fix.label,
                    onClick: standing(acts, () => acts.fix!(fix)),
                }),
            ),
        ),
    );
}

const waiting = new WeakMap<Element, Shown>();
// Fixes are asked for as problems come into view: a document may have more than are ever looked at.
const showing = new IntersectionObserver((entries) => {
    const asked = new Map<ProblemActions, Shown[]>();
    for (const { isIntersecting, target } of entries) {
        if (!isIntersecting) continue;
        showing.unobserve(target);
        const shown = waiting.get(target)!;
        asked.set(shown.acts, [...(asked.get(shown.acts) ?? []), shown]);
    }
    for (const [acts, shown] of asked) void offerFixes(acts, shown);
});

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
    const said = [acts.said(problem), problem.note].filter(Boolean).join('; ');
    const text = make('div', 'problem-item__text');
    text.append(about(problem, object, acts), make('p', 'problem-item__said', `${said}.`));
    if (problem.stands) {
        const font = problem.stands === 'file' && command === 'font';
        const stands = say(font ? 'problems.stands-font' : STANDS[problem.stands]);
        text.append(make('p', 'problem-item__stands', stands));
    }
    item.append(text);
    if (!placed) return item;
    const controls = actions(problem, acts);
    item.append(controls);
    if (acts.fixes) {
        waiting.set(item, { problem, acts, controls });
        showing.observe(item);
    }
    return item;
}
