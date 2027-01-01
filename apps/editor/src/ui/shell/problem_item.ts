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
import type { PlacedProblem, Problem, ProblemDetails, StandIn } from '../../protocol';
import { adoptSheet } from '../kit/adopt_sheet';
import { button, type ButtonOptions } from '../kit/button';
import { make } from '../kit/dom';
import css from './problem_item.css?text';

adoptSheet(css);

/** A problem to show: one of the whole document, as an export's refusal, has no place in it. */
type ShownProblem = PlacedProblem | { code: number; from: null; to: null };

/** An object of a page's own standing wholly off it, past its bleed and slug (4000 +
 * LITRYN_PUBLISHING_WARNING_OFF_PAGE): the warning stands at the whole object. */
const OFF_PAGE = 4005;
/** Text in a family, face or character no font has (LANGUAGE "Selection"). */
const MISSING_FONT = 3421;

/** The source problems were found in, and what acts on them there. */
export interface ProblemActions {
    /** That source, joined once something reads it. */
    text(): string;
    /** What is wrong with it, by its code. */
    said(problem: Pick<Problem, 'code'>): string;
    /** The line a place in the source is on, the first one 1. */
    line(at: number): number;
    /** Whether the source is still that one, with nothing on its way: else nothing acts. */
    current(): boolean;
    /** Shows the problem's source in Source. */
    show(problem: PlacedProblem): void;
    /** What mends each of `problems`; with none, no fix is offered. */
    fixes?(problems: readonly PlacedProblem[]): Promise<readonly (readonly ProblemFix[])[]>;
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

/** What an item shows: the problem, what more there is to say of it, and what acts on it. */
interface Shown {
    readonly problem: ShownProblem;
    readonly details: ProblemDetails;
    readonly acts: ProblemActions;
}

/** The object, the source in error where that says more, and the line; what is wrong; and what
 * stands in its place. */
function words({ problem, details, acts }: Shown) {
    const placed = problem.from !== null;
    const { command, object } = placed
        ? problemObject(acts.text(), details.command)
        : { command: '', object: 'Document' };
    const line = make('p', 'problem-item__about');
    if (problem.code >= 4000) line.append(make('span', 'problem-item__warning', 'Warning'), ' ');
    line.append(make('strong', 'problem-item__object', object));
    if (placed) {
        const source = problemSource(acts.text(), problem, details.command);
        if (source) line.append(' ', make('code', 'problem-item__source', source));
        line.append(' ', make('span', 'problem-item__line', `Line ${acts.line(problem.from)}`));
    }
    const said = [acts.said(problem), details.note].filter(Boolean).join('; ');
    const text = make('div', 'problem-item__text');
    text.append(line, make('p', 'problem-item__said', `${said}.`));
    if (details.stands) {
        const stands =
            problem.code === MISSING_FONT
                ? 'problems.stands-missing-font'
                : details.stands === 'file' && command === 'font'
                  ? 'problems.stands-font'
                  : STANDS[details.stands];
        text.append(make('p', 'problem-item__stands', say(stands)));
    }
    return text;
}

/** An item, and what it shows now, which each of its controls acts on. */
interface Item {
    shown: Shown;
    text: HTMLElement;
    readonly controls: HTMLElement | null;
    /** The fixes offered, by their controls. */
    offered: ReadonlyMap<string, ProblemFix>;
}
const items = new WeakMap<Element, Item>();

/** A control of `item`: it does `act` while the source stands. */
const control = (
    item: Item,
    options: Omit<ButtonOptions, 'onClick'>,
    act: (acts: ProblemActions, problem: PlacedProblem) => void,
) =>
    button({
        ...options,
        onClick() {
            const { problem, acts } = item.shown;
            if (problem.from !== null && acts.current()) act(acts, problem);
        },
    });

/** A control of `item` that puts its problem right, `key` how. */
function mender(
    item: Item,
    key: string,
    options: Omit<ButtonOptions, 'test' | 'onClick'>,
    act: (acts: ProblemActions, problem: PlacedProblem) => void,
) {
    const made = control(item, { ...options, test: 'problem.fix' }, act);
    made.dataset.testKey = key;
    return made;
}

function addActions(item: Item, row: HTMLElement) {
    row.append(
        control(item, { label: 'Show in Source', test: 'problem.show' }, (acts, problem) =>
            acts.show(problem),
        ),
    );
    if (item.shown.problem.code !== OFF_PAGE || !item.shown.acts.ontoPage) return;
    const label = 'Bring onto Page',
        title = 'Move it the least way that puts it whole on its page: one Undo step';
    row.append(
        mender(item, 'onto-page', { label, title }, (acts, problem) =>
            acts.ontoPage!(problem.from),
        ),
    );
}

/** Offers `fixes`, their controls made anew only where they read otherwise. */
function offer(item: Item, fixes: readonly ProblemFix[]) {
    const named = new Map(fixes.map((fix) => [`${fix.kind} ${fix.label}`, fix])),
        before = [...item.offered.keys()].join('\n');
    item.offered = named;
    if (before === [...named.keys()].join('\n')) return;
    for (const made of item.controls!.querySelectorAll('[data-fix]')) made.remove();
    for (const [name, { kind, label }] of named) {
        const made = mender(item, kind, { label }, (acts) => acts.fix!(item.offered.get(name)!));
        made.dataset.fix = '';
        item.controls!.append(made);
    }
}

/** Gives `asking`, whose problems act by `acts`, their fixes, asked for in one question. */
async function offerFixes(acts: ProblemActions, asking: readonly Item[]) {
    const asked = asking.map(({ shown }) => shown),
        problems = asked.map(({ problem }) => problem as PlacedProblem);
    // Without an answer (the source changes, the host is gone) they stand as they are.
    const all = await acts.fixes!(problems).catch(() => null);
    all?.forEach((fixes, i) => {
        if (asking[i]!.shown === asked[i]) offer(asking[i]!, fixes);
    });
}

// Fixes are asked for as problems come into view: a document may have more than are ever looked at.
const showing = new IntersectionObserver((entries) => {
    const asked = new Map<ProblemActions, Item[]>();
    for (const { isIntersecting, target } of entries) {
        if (!isIntersecting) continue;
        showing.unobserve(target);
        const item = items.get(target)!,
            { acts } = item.shown;
        asked.set(acts, [...(asked.get(acts) ?? []), item]);
    }
    for (const [acts, asking] of asked) void offerFixes(acts, asking);
});

/** Asks for the fixes of the item `element` shows once it is in view, again where it asked before. */
function awaitView(element: Element, { shown }: Item) {
    if (!shown.acts.fixes || shown.problem.from === null) return;
    showing.unobserve(element);
    showing.observe(element);
}

/** The item for `problem`. */
export function problemItem(problem: ShownProblem, details: ProblemDetails, acts: ProblemActions) {
    const element = make('li', 'problem-item'),
        shown = { problem, details, acts },
        controls = problem.from === null ? null : make('div', 'problem-item__actions'),
        item: Item = { shown, text: words(shown), controls, offered: new Map() };
    element.dataset.test = 'problem.item';
    element.dataset.code = String(problem.code);
    element.dataset.severity = problem.code >= 4000 ? 'warning' : 'error';
    element.append(item.text);
    if (controls) {
        addActions(item, controls);
        element.append(controls);
    }
    items.set(element, item);
    awaitView(element, item);
    return element;
}

/** Shows in the item `element` its problem as it is now, of the same code: a control that still
 * stands stays, and the keyboard with it. */
export function refreshItem(
    element: Element,
    problem: ShownProblem,
    details: ProblemDetails,
    acts: ProblemActions,
) {
    const item = items.get(element)!,
        before = item.shown;
    item.shown = { problem, details, acts };
    const text = words(item.shown);
    if (text.textContent !== item.text.textContent) {
        item.text.replaceWith(text);
        item.text = text;
    }
    if (before.acts !== acts || before.problem !== problem) awaitView(element, item);
}
