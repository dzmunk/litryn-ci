import { type EditorView, type Panel, type ViewUpdate } from '@codemirror/view';
import {
    SearchQuery,
    getSearchQuery,
    setSearchQuery,
    findNext,
    findPrevious,
    closeSearchPanel,
    replaceNext,
    replaceAll,
} from '@codemirror/search';
import { installIcons } from './icons';

// CodeMirror owns matching and changes. This panel is source-view UI only;
// replacements follow the same native source queue/history as ordinary typing.
export function sourceSearchPanel(view: EditorView): Panel {
    const dom = document.createElement('div');
    dom.className = 'cm-search source-search';
    dom.setAttribute('role', 'search');
    dom.setAttribute('aria-label', 'Find in source');
    dom.innerHTML = `<div class="source-search-heading"><strong>Find in source</strong><button type="button" data-search="close" data-icon="close" aria-label="Close Find (Escape)" title="Close Find (Escape)"></button></div>
    <div class="source-search-row"><input name="search" main-field="true" aria-label="Find in source" placeholder="Find text…" autocomplete="off" spellcheck="false"><button type="button" data-search="previous" data-icon="up" aria-label="Previous match (Shift+Enter)" title="Previous match (Shift+Enter)"></button><button type="button" data-search="next" data-icon="down" aria-label="Next match (Enter)" title="Next match (Enter)"></button></div>
    <div class="source-search-options"><button type="button" data-search="case" aria-pressed="false" title="Match case">Match case</button><button type="button" data-search="word" aria-pressed="false" title="Match whole words">Whole word</button><span class="source-search-count" role="status" aria-live="polite"></span></div>
    <details><summary>Replace in source</summary><div class="source-search-row"><input name="replace" aria-label="Replace with" placeholder="Replace with…" autocomplete="off" spellcheck="false"><button type="button" data-search="replace">Replace</button><button type="button" data-search="all">Replace all</button></div></details>`;
    installIcons(dom);
    const input = dom.querySelector<HTMLInputElement>('[name=search]')!;
    const replacement = dom.querySelector<HTMLInputElement>('[name=replace]')!;
    const count = dom.querySelector<HTMLElement>('.source-search-count')!;
    const button = (name: string) => dom.querySelector<HTMLButtonElement>(`[data-search=${name}]`)!;
    let matches: Array<{ from: number; to: number }> = [],
        limited = false;
    function sync() {
        const query = getSearchQuery(view.state);
        if (input.value !== query.search) input.value = query.search;
        if (replacement.value !== query.replace) replacement.value = query.replace;
        button('case').setAttribute('aria-pressed', String(query.caseSensitive));
        button('word').setAttribute('aria-pressed', String(query.wholeWord));
    }
    function scan() {
        matches = [];
        limited = false;
        const query = getSearchQuery(view.state);
        if (query.valid) {
            const cursor = query.getCursor(view.state);
            for (let item = cursor.next(); !item.done; item = cursor.next()) {
                if (matches.length === 10000) {
                    limited = true;
                    break;
                }
                matches.push(item.value);
            }
        }
    }
    function status() {
        const query = getSearchQuery(view.state),
            selection = view.state.selection.main;
        let lo = 0,
            hi = matches.length;
        while (lo < hi) {
            const mid = (lo + hi) >>> 1;
            if (matches[mid].from < selection.from) lo = mid + 1;
            else hi = mid;
        }
        const selected = matches[lo]?.from === selection.from && matches[lo]?.to === selection.to;
        count.textContent = !query.search
            ? 'Enter text to find'
            : !matches.length
              ? 'No matches'
              : selected
                ? `${lo + 1} of ${matches.length}${limited ? '+' : ''}`
                : `${matches.length}${limited ? '+' : ''} match${matches.length === 1 ? '' : 'es'}`;
        input.setAttribute('aria-invalid', String(!!query.search && !query.valid));
        for (const name of ['next', 'previous', 'replace', 'all'])
            button(name).disabled = !query.valid || !matches.length;
    }
    function query(change: Partial<{ caseSensitive: boolean; wholeWord: boolean }> = {}) {
        const previous = getSearchQuery(view.state);
        view.dispatch({
            effects: setSearchQuery.of(
                new SearchQuery({
                    search: input.value,
                    replace: replacement.value,
                    caseSensitive: previous.caseSensitive,
                    wholeWord: previous.wholeWord,
                    literal: true,
                    ...change,
                }),
            ),
        });
    }
    input.addEventListener('input', () => query());
    replacement.addEventListener('input', () => query());
    button('case').addEventListener('click', () =>
        query({ caseSensitive: !getSearchQuery(view.state).caseSensitive }),
    );
    button('word').addEventListener('click', () =>
        query({ wholeWord: !getSearchQuery(view.state).wholeWord }),
    );
    button('next').addEventListener('click', () => findNext(view));
    button('previous').addEventListener('click', () => findPrevious(view));
    button('replace').addEventListener('click', () => replaceNext(view));
    button('all').addEventListener('click', () => replaceAll(view));
    const close = () => {
        closeSearchPanel(view);
        view.focus();
    };
    button('close').addEventListener('click', close);
    dom.addEventListener('keydown', (event) => {
        if (event.isComposing) return;
        if (event.key === 'Escape') {
            event.preventDefault();
            event.stopPropagation();
            close();
        } else if (
            event.key === 'Enter' &&
            (event.target === input || event.target === replacement)
        ) {
            event.preventDefault();
            event.stopPropagation();
            if (event.target === replacement) replaceNext(view);
            else (event.shiftKey ? findPrevious : findNext)(view);
        }
    });
    sync();
    scan();
    status();
    return {
        dom,
        top: true,
        update(update: ViewUpdate) {
            const changed = update.transactions.some((t) =>
                t.effects.some((e) => e.is(setSearchQuery)),
            );
            if (changed) sync();
            if (changed || update.docChanged) scan();
            if (changed || update.docChanged || update.selectionSet) status();
        },
    };
}
