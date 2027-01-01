// The source pane's find bar (Ctrl+F; its Replace row Ctrl+H): Match case, Whole
// word, the count, previous and next, Replace and Replace All. CodeMirror owns matching and the
// changes; a replacement goes through the same native source queue and history as typing, and
// Replace All is one Undo step.
import findBarCss from './find_bar.css?text';
import {
    closeSearchPanel,
    findNext,
    findPrevious,
    getSearchQuery,
    replaceAll,
    replaceNext,
    SearchQuery,
    setSearchQuery,
} from '@codemirror/search';
import type { EditorView, Panel, ViewUpdate } from '@codemirror/view';
import { adoptSheet } from '../kit/adopt_sheet';
import { button, type ButtonOptions } from '../kit/button';
import { make } from '../kit/dom';
import { say } from '../../messages/say';

// Opens the replace row of a view's open find bar and focuses its field (Ctrl+H).
const replaceRows = new WeakMap<EditorView, () => void>();
export const openReplace = (view: EditorView) => replaceRows.get(view)?.();

/** Counts are kept for at most this many matches, then shown with a `+`. */
const COUNTED = 10000;

function field(label: string, placeholder: string) {
    const input = make('input', 'find-bar__field');
    input.setAttribute('aria-label', label);
    input.placeholder = placeholder;
    input.autocomplete = 'off';
    input.spellcheck = false;
    return input;
}

/** Where a find bar finds: the source text, or the text the page shows. */
type FindWhere = 'source' | 'page';
const WHERE = {
    source: { title: 'Find in Source', replace: 'Replace in Source' },
    page: { title: 'Find on the Page', replace: 'Replace on the Page' },
};

/** A find bar's controls, the source pane's and the page's alike. */
export function findBarParts(where: FindWhere) {
    const input = field(WHERE[where].title, 'Find text…');
    input.dataset.test = 'search.text';
    input.setAttribute('main-field', 'true');
    const replacement = field('Replace with', 'Replace with…');
    replacement.dataset.test = 'search.replacement';
    const verb = (options: ButtonOptions) =>
        button({ variant: 'quiet', iconOnly: !!options.icon, ...options });
    const option = (options: ButtonOptions) => {
        const b = verb(options);
        b.classList.add('find-bar__option');
        b.setAttribute('aria-pressed', 'false');
        return b;
    };
    const count = make('span', 'find-bar__count');
    count.dataset.test = 'search.count';
    count.setAttribute('role', 'status');
    count.setAttribute('aria-live', 'polite');
    const replaceRow = make('details', 'find-bar__replace');
    replaceRow.dataset.test = 'search.replace-panel';
    return {
        input,
        replacement,
        count,
        replaceRow,
        close: verb({ label: 'Close Find (Escape)', test: 'search.close', icon: 'x' }),
        previous: verb({
            label: 'Previous match (Shift+Enter)',
            test: 'search.previous',
            icon: 'chevron-up',
        }),
        next: verb({ label: 'Next match (Enter)', test: 'search.next', icon: 'chevron-down' }),
        matchCase: option({ label: 'Match case', test: 'search.match-case' }),
        wholeWord: option({ label: 'Whole word', test: 'search.whole-word' }),
        replace: verb({ label: 'Replace', test: 'search.replace' }),
        all: verb({ label: 'Replace all', test: 'search.replace-all' }),
    };
}
type Parts = ReturnType<typeof findBarParts>;

/** A find bar's controls laid out: its title and Close, the field with Previous and Next, the
 * options and the count, then the Replace row. */
export function findBarLayout(parts: Parts, where: FindWhere) {
    adoptSheet(findBarCss);
    const dom = make('div', 'find-bar');
    if (where === 'source') {
        dom.classList.add('cm-search');
        dom.dataset.test = 'search.panel';
    }
    dom.setAttribute('role', 'search');
    dom.setAttribute('aria-label', WHERE[where].title);
    const row = (...children: HTMLElement[]) => {
        const r = make('div', 'find-bar__row');
        r.append(...children);
        return r;
    };
    const heading = row(make('strong', 'find-bar__title', WHERE[where].title), parts.close);
    heading.classList.add('find-bar__heading');
    const options = row(parts.matchCase, parts.wholeWord, parts.count);
    options.classList.add('find-bar__options');
    parts.replaceRow.append(
        make('summary', 'find-bar__summary', WHERE[where].replace),
        row(parts.replacement, parts.replace, parts.all),
    );
    dom.append(heading, row(parts.input, parts.previous, parts.next), options, parts.replaceRow);
    return dom;
}

// The matches of the current query, kept sorted by position for the count.
function scan(view: EditorView) {
    const matches: { from: number; to: number }[] = [];
    const query = getSearchQuery(view.state);
    if (!query.valid) return { matches, limited: false };
    const cursor = query.getCursor(view.state);
    for (let item = cursor.next(); !item.done; item = cursor.next()) {
        if (matches.length === COUNTED) return { matches, limited: true };
        matches.push(item.value);
    }
    return { matches, limited: false };
}

/** The count a find bar shows: which match is selected (1-based, 0 for none) of how many, with a
 * `+` when there were more than were counted. */
export function findCount(search: string, count: number, limited: boolean, current: number) {
    const plus = limited ? '+' : '';
    if (!search) return say('find.enter');
    if (!count) return say('find.none');
    if (current) return say('find.at', { current: String(current), count: `${count}${plus}` });
    return count === 1 && !limited
        ? say('find.one')
        : say('find.many', { count: `${count}${plus}` });
}

/** The steps and replacements, barred while there is no match to take. */
export function barSteps(parts: Parts, search: string, count: number) {
    const why = count ? '' : findCount(search, 0, false, 0);
    for (const b of [parts.next, parts.previous, parts.replace, parts.all]) b.setDisabled(why);
}

function countText(view: EditorView, found: ReturnType<typeof scan>) {
    const { matches, limited } = found;
    const selection = view.state.selection.main;
    let lo = 0,
        hi = matches.length;
    while (lo < hi) {
        const mid = (lo + hi) >>> 1;
        if (matches[mid]!.from < selection.from) lo = mid + 1;
        else hi = mid;
    }
    const selected = matches[lo]?.from === selection.from && matches[lo]?.to === selection.to;
    return findCount(
        getSearchQuery(view.state).search,
        matches.length,
        limited,
        selected ? lo + 1 : 0,
    );
}

export type FindAction = (step: -1 | 0 | 1, replace?: 'one' | 'all') => void;

/** The bar's query as its controls hold it. */
export const findQuery = (parts: Parts) => ({
    search: parts.input.value,
    replace: parts.replacement.value,
    caseSensitive: parts.matchCase.getAttribute('aria-pressed') === 'true',
    wholeWord: parts.wholeWord.getAttribute('aria-pressed') === 'true',
});

/** The controls' clicks and the fields' keys: Enter the next match, Shift+Enter the previous,
 * Enter in the Replace field Replace, Escape closes. */
export function bindFind(
    parts: Parts,
    root: HTMLElement,
    run: FindAction,
    changed: () => void,
    close: () => void,
) {
    const toggle = (option: HTMLButtonElement) => {
        option.setAttribute('aria-pressed', String(option.getAttribute('aria-pressed') !== 'true'));
        changed();
    };
    parts.input.addEventListener('input', changed);
    parts.matchCase.addEventListener('click', () => toggle(parts.matchCase));
    parts.wholeWord.addEventListener('click', () => toggle(parts.wholeWord));
    parts.next.addEventListener('click', () => run(1));
    parts.previous.addEventListener('click', () => run(-1));
    parts.replace.addEventListener('click', () => run(0, 'one'));
    parts.all.addEventListener('click', () => run(0, 'all'));
    parts.close.addEventListener('click', close);
    root.addEventListener('keydown', (event) => {
        if (event.isComposing) return;
        const inField = event.target === parts.input || event.target === parts.replacement;
        if (event.key !== 'Escape' && !(event.key === 'Enter' && inField)) return;
        event.preventDefault();
        event.stopPropagation();
        if (event.key === 'Escape') close();
        else if (event.target === parts.replacement) run(0, 'one');
        else run(event.shiftKey ? -1 : 1);
    });
}

function bind(view: EditorView, parts: Parts, dom: HTMLElement) {
    const changed = () => {
        const next = new SearchQuery({ ...findQuery(parts), literal: true });
        view.dispatch({ effects: setSearchQuery.of(next) });
    };
    const run: FindAction = (step, replace) => {
        if (replace === 'one') replaceNext(view);
        else if (replace === 'all') replaceAll(view);
        else if (step === -1) findPrevious(view);
        else findNext(view);
    };
    parts.replacement.addEventListener('input', changed);
    bindFind(parts, dom, run, changed, () => {
        closeSearchPanel(view);
        view.focus();
    });
}

/** CodeMirror's search panel for the source pane. */
export function findBar(view: EditorView): Panel {
    const parts = findBarParts('source');
    const dom = findBarLayout(parts, 'source');
    replaceRows.set(view, () => {
        parts.replaceRow.open = true;
        parts.replacement.focus();
    });
    let found = scan(view);
    const sync = () => {
        const query = getSearchQuery(view.state);
        if (parts.input.value !== query.search) parts.input.value = query.search;
        if (parts.replacement.value !== query.replace) parts.replacement.value = query.replace;
        parts.matchCase.setAttribute('aria-pressed', String(query.caseSensitive));
        parts.wholeWord.setAttribute('aria-pressed', String(query.wholeWord));
    };
    const status = () => {
        const query = getSearchQuery(view.state);
        parts.count.textContent = countText(view, found);
        parts.input.setAttribute('aria-invalid', String(!!query.search && !query.valid));
        barSteps(parts, query.search, found.matches.length);
    };
    bind(view, parts, dom);
    sync();
    status();
    return {
        dom,
        top: true,
        // Opened, it focuses its field, as CodeMirror's own panel does.
        mount() {
            parts.input.focus();
            parts.input.select();
        },
        destroy() {
            replaceRows.delete(view);
        },
        update(update: ViewUpdate) {
            const changed = update.transactions.some((t) =>
                t.effects.some((e) => e.is(setSearchQuery)),
            );
            if (changed) sync();
            if (changed || update.docChanged) found = scan(view);
            if (changed || update.docChanged || update.selectionSet) status();
        },
    };
}
