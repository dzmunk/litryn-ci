// Layers › In text (EDITOR_APP "Objects in text"): the objects written in text whose lines stand on
// the page Layers shows, each named by its command and where it stands. Choosing one makes it the
// selection's subject, which Properties shows; its menu (Shift+F10) shows its command in Source.
import { generatedList, inTextSubject, shownTextObjects } from '../../commands/text_object_choice';
import type { EditorState } from '../../state/slices';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { contextMenu } from '../kit/menu';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';

/** A row: the object's key, its name and whether it is the subject. */
type InTextRow = { key: string; label: string; selected: boolean };

const STANDS: Readonly<Record<string, string>> = {
    free: 'free',
    above: 'above',
    top: 'column top',
    bottom: 'column bottom',
    outside: 'outside margin',
    inside: 'inside margin',
};

/** The rows of the chosen object's page, else of the page selected (else the first), in the order
 * the text writes them: an object chosen on another page (on the canvas, or by Undo) shows its
 * own row chosen. */
function inTextRows(state: EditorState): InTextRow[] {
    const objects = shownTextObjects(state);
    const pages = state.model.publishing?.graph.pages ?? [];
    if (!objects?.length || !pages.length) return [];
    const subject = state.selection.subject;
    const chosen =
        subject.kind === 'in-text'
            ? objects.find((o) => inTextSubject(o, '').key === subject.key)
            : undefined;
    const page =
        chosen?.page ??
        Math.max(
            pages.findIndex((p) => p.id === state.selection.page),
            0,
        );
    return objects
        .filter((o) => o.page === page)
        .map((o) => {
            const shown = inTextSubject(o, '');
            const anchor =
                o.options.find(([name]) => name === 'anchor')?.[1] ??
                (o.command === 'figure' ? 'above' : 'inline');
            const label = generatedList(o)
                ? shown.what
                : `${shown.what} · ${STANDS[anchor] ?? 'in its line'}`;
            return {
                key: shown.key,
                label,
                selected: subject.kind === 'in-text' && subject.key === shown.key,
            };
        });
}

const sameRows = (a: InTextRow[], b: InTextRow[]) => JSON.stringify(a) === JSON.stringify(b);

function row(ui: UiContext, r: InTextRow) {
    const li = make('li', 'layers-in-text__row');
    const pick = button({
        label: r.label,
        variant: 'quiet',
        test: 'layers.in-text-select',
        onClick: () => void ui.commands.run('object.select-in-text', r.key),
    });
    // Its key, as the canvas names the object it paints (`data-object`).
    pick.dataset.object = r.key;
    pick.addEventListener('keydown', (event) => {
        if (event.key !== 'Backspace' && event.key !== 'Delete') return;
        event.preventDefault();
        event.stopPropagation();
        if (!event.repeat && pick.isConnected) void ui.commands.run('object.delete-in-text', r.key);
    });
    pick.setAttribute('aria-pressed', String(r.selected));
    contextMenu(
        pick,
        r.label,
        () => [
            {
                label: 'Show in Source',
                test: 'layers.in-text-reveal',
                onSelect: () =>
                    void ui.commands
                        .run('object.select-in-text', r.key)
                        .then(() => ui.commands.run('selection.show-in-source')),
            },
        ],
        { test: 'layers.in-text-menu' },
    );
    li.append(pick);
    return li;
}

export function createInTextList(ui: UiContext) {
    const root = panelSection({ title: 'In text', test: 'layers.in-text' });
    const list = make('ul', 'layers-in-text');
    list.setAttribute('aria-label', 'Objects in text on this page');
    root.body.append(list);
    const unwatch = ui.store.watch(
        inTextRows,
        (rows) => {
            root.hidden = !rows.length;
            const focused = list.contains(document.activeElement)
                ? (document.activeElement as HTMLElement).dataset.object
                : undefined;
            list.replaceChildren(...rows.map((r) => row(ui, r)));
            if (focused)
                list.querySelector<HTMLElement>(`[data-object="${CSS.escape(focused)}"]`)?.focus({
                    preventScroll: true,
                });
        },
        sameRows,
    );
    // Shown, the objects are wanted: read now, and at each paint after.
    void ui.commands.run('object.read-in-text');
    return { root, destroy: unwatch };
}
