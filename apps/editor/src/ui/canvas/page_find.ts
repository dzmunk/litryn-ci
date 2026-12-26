// The page's find bar (Ctrl+F, its Replace row Ctrl+H, while the page holds the keyboard): the
// source pane's find bar's controls over the page. It stands over the top of the pages, never
// moving them; the matches on the pages shown are highlighted, Enter and Shift+Enter select the
// next and previous (one in overset text in Source), Replace writes the selected one and Replace
// All every one, each one Undo step. Typing goes on in the field; the page keeps its matches
// current as the document changes.
import pageFindCss from './page_find.css?text';
import type { PageFindResult } from '../../commands/page_find';
import type { FindQuery } from '../../edits/find_matches';
import { say } from '../../messages/say';
import { adoptSheet } from '../kit/adopt_sheet';
import { type UiContext, runCommand } from '../shell/context';
import {
    bindFind,
    findBarLayout,
    findBarParts,
    findCount,
    findQuery,
    type FindAction,
} from '../source/find_bar';

function countText(query: FindQuery, result: PageFindResult | null) {
    if (query.search && !result) return '';
    // A match in overset text is selected in Source, which the count says.
    if (result?.overset && result.current)
        return say('find.at-overset', {
            current: String(result.current),
            count: `${result.count}${result.limited ? '+' : ''}`,
        });
    return findCount(query.search, result?.count ?? 0, !!result?.limited, result?.current ?? 0);
}

type Parts = ReturnType<typeof findBarParts>;
/** The bar's shown state: the last matches reported. */
interface Shown {
    result: PageFindResult | null;
}

/** The count, and the steps and replacements enabled only with matches. */
function showStatus(parts: Parts, shown: Shown) {
    const q = findQuery(parts);
    parts.count.textContent = countText(q, shown.result);
    const none = !q.search || !shown.result?.count;
    for (const b of [parts.next, parts.previous, parts.replace, parts.all]) b.disabled = none;
}

/** Runs the page's find; each run reports its matches, and the bar has the keyboard back when a step
 * or a replacement is over, which the page takes to select them. `again` finds them in a new
 * publication: after the step or the replacement under way, which it would overtake. */
function runner(ui: UiContext, parts: Parts, root: HTMLElement, shown: Shown) {
    let acting = 0,
        due = false;
    const run: FindAction = async (step, replace) => {
        if (root.hidden) return;
        const held = document.activeElement;
        const field = held === parts.replacement ? parts.replacement : parts.input;
        const acts = step || replace ? 1 : 0;
        acting += acts;
        await runCommand(ui, 'find.page', {
            query: findQuery(parts),
            step,
            replace,
            report(next: PageFindResult) {
                shown.result = next;
                showStatus(parts, shown);
            },
        });
        acting -= acts;
        // The person may have closed the bar since, or gone to another of its controls.
        const now = document.activeElement;
        if (acts && !root.hidden && (now === held || !root.contains(now))) field.focus();
        if (due) again();
    };
    const again = () => {
        due = acting > 0;
        if (!due && !root.hidden && parts.input.value) void run(0);
    };
    return { run, again };
}

// The first keystroke after Ctrl+F must reach the field, even on a slow link.
// Build it synchronously on first use. Matching loads on the first query.
export function mountPageFind(ui: UiContext, pane: HTMLElement) {
    let open: ((replace: boolean) => void) | undefined;
    ui.events.on('open-page-find', (replace) => {
        open ??= createPageFind(ui, pane);
        open(replace);
    });
}

function createPageFind(ui: UiContext, pane: HTMLElement) {
    const parts = findBarParts('page');
    const root = findBarLayout(parts, 'page');
    adoptSheet(pageFindCss);
    root.classList.add('page-find');
    root.dataset.test = 'page-find.panel';
    root.hidden = true;
    const shown: Shown = { result: null };
    const { run, again } = runner(ui, parts, root, shown);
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
    bindFind(parts, root, run, changed, close);
    const open = (replace: boolean) => {
        root.hidden = false;
        if (replace) parts.replaceRow.open = true;
        const field = replace ? parts.replacement : parts.input;
        field.focus();
        field.select();
        showStatus(parts, shown);
        if (parts.input.value) run(0);
    };
    // A new publication shows the matches of its own text.
    ui.store.watch(
        (s) => s.publication.id,
        () => {
            shown.result = null;
            again();
        },
    );
    pane.append(root);
    return open;
}
