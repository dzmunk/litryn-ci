// The page's find bar (Ctrl+F, its Replace row Ctrl+H, while the page holds the keyboard): the
// source pane's find bar's controls over the page. It stands over the top of the pages, never
// moving them; the matches the page shows are highlighted, Enter and Shift+Enter select the next
// and previous there, Replace writes the selected one and Replace All every one, each one Undo
// step. Typing goes on in the field; the page keeps its matches current as the document changes.
import './page_find.css';
import type { PageFindResult } from '../../commands/page_find';
import type { FindQuery } from '../../edits/find_matches';
import { type UiContext, runCommand } from '../shell/context';
import { findBarLayout, findBarParts, findCount } from '../source/find_bar';

function countText(query: FindQuery, result: PageFindResult | null) {
    if (query.search && !result) return '';
    return findCount(query.search, result?.count ?? 0, !!result?.limited, result?.current ?? 0);
}

type Parts = ReturnType<typeof findBarParts>;
type Run = (step: -1 | 0 | 1, replace?: 'one' | 'all') => void;

/** The bar's query as its controls hold it. */
const queryOf = (parts: Parts): FindQuery => ({
    search: parts.input.value,
    replace: parts.replacement.value,
    caseSensitive: parts.matchCase.getAttribute('aria-pressed') === 'true',
    wholeWord: parts.wholeWord.getAttribute('aria-pressed') === 'true',
});

/** The controls' clicks and the fields' keys: Enter the next match, Shift+Enter the previous,
 * Enter in the Replace field Replace, Escape closes. */
function bindControls(
    parts: Parts,
    root: HTMLElement,
    run: Run,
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

/** The bar's shown state: the last matches reported. */
interface Shown {
    result: PageFindResult | null;
}

/** The count, and the steps and replacements enabled only with matches. */
function showStatus(parts: Parts, shown: Shown) {
    const q = queryOf(parts);
    parts.count.textContent = countText(q, shown.result);
    const none = !q.search || !shown.result?.count;
    for (const b of [parts.next, parts.previous, parts.replace, parts.all]) b.disabled = none;
}

/** Runs the page's find; each run reports its matches, and the field keeps the keyboard while
 * the page selects them. */
function runner(ui: UiContext, parts: Parts, root: HTMLElement, shown: Shown): Run {
    return (step, replace) => {
        if (root.hidden) return;
        const keep = document.activeElement === parts.replacement ? parts.replacement : parts.input;
        runCommand(ui, 'find.page', {
            query: queryOf(parts),
            step,
            replace,
            report(next: PageFindResult) {
                shown.result = next;
                showStatus(parts, shown);
                if (step || replace) keep.focus();
            },
        });
    };
}

export function createPageFind(ui: UiContext) {
    const parts = findBarParts('page');
    const root = findBarLayout(parts, 'page');
    root.classList.add('page-find');
    root.dataset.test = 'page-find.panel';
    root.hidden = true;
    const shown: Shown = { result: null };
    const run = runner(ui, parts, root, shown);
    const changed = () => {
        shown.result = null;
        showStatus(parts, shown);
        if (parts.input.value) run(0);
        else runCommand(ui, 'find.page-close');
    };
    const close = () => {
        root.hidden = true;
        shown.result = null;
        runCommand(ui, 'find.page-close');
        ui.events.emit('focus-page');
    };
    bindControls(parts, root, run, changed, close);
    const open = (replace: boolean) => {
        root.hidden = false;
        if (replace) parts.replaceRow.open = true;
        const field = replace ? parts.replacement : parts.input;
        field.focus();
        field.select();
        showStatus(parts, shown);
        if (parts.input.value) run(0);
    };
    const unwatch = [
        ui.events.on('open-page-find', open),
        // A new page shows the matches of its own text.
        ui.store.watch(
            (s) => s.publication.id,
            () => {
                shown.result = null;
                if (!root.hidden && parts.input.value) run(0);
            },
        ),
    ];
    showStatus(parts, shown);
    return {
        root,
        destroy() {
            unwatch.forEach((stop) => stop());
            root.remove();
        },
    };
}
