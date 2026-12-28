// The dock's Styles tab (the workspace design's Dock): every style the document declares, then
// each library's, read-only with a lock, and No style, which takes a story's or an element's own
// style away. Enter or a double click gives the page caret's paragraph the style; the row's
// context menu (or Shift+F10) also gives it to the selected text, the story, or the heading, list
// or figure at the caret, and opens Edit Style or New Style from Preset. Each is the
// command the menus run, one Undo step. The preset action also stands above the
// list, so it can make the first style. A refusal shows under the list.
import { DOCUMENT_STYLE, libraryOf, styleLabel, unnamedStyle } from '../../edits/styles';
import { say } from '../../messages/say';
import type { PublishingState } from '../../protocol';
import type { EditorState, Outcome } from '../../state/slices';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { type ListRowOptions, list } from '../kit/list';
import { type MenuItem, contextMenu } from '../kit/menu';
import type { UiContext } from '../shell/context';

type Style = PublishingState['styles'][number];

function styleDetail(style: Style, all: readonly Style[], library: string): string {
    if (library) return `${library} library, read-only`;
    const base = style.base === null ? '' : `based on ${all[style.base]?.id ?? ''}`;
    const n = style.nameReferences;
    const refs = n === undefined ? '' : n === 1 ? '1 name reference' : `${n} name references`;
    return [base, refs].filter(Boolean).join(' · ');
}

/** The rows: No style, the document's styles in declaration order, then each library's; not the
 * document's own style, which no paragraph, story or element takes (Edit Style shows it). */
function styleRows(all: readonly Style[]): ListRowOptions[] {
    const styles = all.filter((s) => s.id !== DOCUMENT_STYLE);
    const own = styles.filter((s) => !libraryOf(s.id));
    const libraries = styles.filter((s) => libraryOf(s.id));
    libraries.sort((a, b) => libraryOf(a.id).localeCompare(libraryOf(b.id)));
    const rows = [...own, ...libraries].map((s) => {
        const library = libraryOf(s.id);
        return {
            key: s.id,
            label: styleLabel(s),
            detail: styleDetail(s, all, library),
            icon: library ? 'lock' : 'pilcrow',
        };
    });
    return styles.length ? [{ key: '', label: 'No style', icon: 'x' }, ...rows] : [];
}

const stylesOf = (state: EditorState) => state.model.publishing?.graph.styles ?? [];

/** What the menu offers for a row: `key` '' is No style, an unnamed key a `for:` style. */
function rowItems(
    key: string | null,
    local: MenuItem[],
    run: (id: string, style: string) => void,
): MenuItem[] {
    const none = key === null;
    const nameable = !none && key !== '' && !unnamedStyle(key);
    const takeable = nameable || key === '';
    const reason = none ? say('dock.choose-style') : key === '' ? '' : say('dock.style-unnamed');
    return [
        {
            label: 'Apply to Paragraph',
            test: 'style.apply-paragraph',
            disabled: !nameable,
            reason: key === '' ? say('dock.paragraph-no-style') : reason,
            onSelect: () => run('paragraph.set-style', key!),
        },
        {
            label: 'Apply to Selected Text',
            test: 'style.apply-selection',
            disabled: !nameable,
            reason: key === '' ? say('dock.selection-no-style') : reason,
            onSelect: () => run('text.set-style', key!),
        },
        {
            label: key === '' ? 'Take Away the Story’s Style' : 'Apply to Story',
            test: 'style.apply-story',
            disabled: !takeable,
            reason,
            onSelect: () => run('story.set-style', key!),
        },
        {
            label:
                key === ''
                    ? 'Take Away the Heading, List or Figure Style'
                    : 'Apply to Heading, List or Figure',
            test: 'style.apply-element',
            disabled: !takeable,
            reason,
            onSelect: () => run('element.set-style', key!),
        },
        'separator',
        {
            label: 'Edit Style…',
            test: 'styles.edit-style',
            disabled: none || key === '',
            reason: say(none ? 'dock.choose-style' : 'dock.no-style-options'),
            onSelect: () => run('style.edit', key!),
        },
        ...local,
    ];
}

/** Runs a dock command for a style, its refusal shown on `error`: Edit Style takes the style,
 * New Style from Preset nothing, the rest the style and the document it was chosen in. */
function runner(ui: UiContext, error: HTMLElement) {
    return async (id: string, style: string) => {
        error.textContent = '';
        const document = ui.store.get().session.document;
        const arg =
            id === 'style.edit'
                ? style
                : id === 'style.new-from-preset'
                  ? undefined
                  : { style, document };
        const outcome = (await ui.commands.run(id, arg)) as Outcome | undefined;
        if (outcome?.kind === 'refused') error.textContent = outcome.reason;
    };
}

function localItems(ui: UiContext, error: HTMLElement, style: string | null): MenuItem[] {
    const reading = ui.store.get().model.publishing;
    const subject = reading?.graph.styles.find((s) => s.id === style);
    const available = !!style && !libraryOf(style) && !!subject?.declaration;
    const reason = say(style === null ? 'dock.choose-style' : 'dock.no-declaration');
    const named =
        available && !subject?.for && style !== DOCUMENT_STYLE && !unnamedStyle(style ?? '');
    const why = available ? say('dock.copy-named') : reason;
    const run = async (id: string) => {
        if (!available || !reading) return;
        error.textContent = '';
        const result = (await ui.commands.run(id, { style, key: reading.key })) as
            | Outcome
            | undefined;
        if (result?.kind === 'refused') error.textContent = result.reason;
    };
    return [
        {
            label: 'Show in Source',
            test: 'styles.show-source',
            disabled: !available,
            reason,
            onSelect: () => run('style.show-source'),
        },
        {
            label: 'Duplicate',
            test: 'styles.duplicate',
            disabled: !named,
            reason: why,
            onSelect: () => run('style.duplicate'),
        },
        {
            label: 'Delete',
            test: 'styles.delete',
            disabled: !named || subject?.nameReferences !== 0,
            reason: !named
                ? why
                : say(subject?.nameReferences === undefined ? 'dock.unknown-uses' : 'dock.in-use'),
            onSelect: () => run('style.delete'),
        },
    ];
}

/** One preset command for the always-visible button and the menu on a style. */
function presetActions(ui: UiContext, run: ReturnType<typeof runner>) {
    const newStyle = 'style.new-from-preset';
    const preset = {
        label: ui.commands.spec(newStyle)!.label,
        test: 'styles.new',
        onSelect: () => void run(newStyle, ''),
    };
    const create = button({
        label: preset.label,
        test: 'styles.create',
        onClick: preset.onSelect,
    });
    create.classList.add('dock__create-style');
    return { create, preset };
}

export function createStylesList(ui: UiContext) {
    const error = make('p', 'dock__error');
    error.dataset.test = 'styles.action-error';
    error.setAttribute('role', 'alert');
    const run = runner(ui, error);
    const { create, preset } = presetActions(ui, run);
    const rows = list({
        label: 'Styles',
        test: 'styles.dock',
        rowTest: 'styles.row',
        onOpen: (style) => {
            if (style && !unnamedStyle(style)) void run('paragraph.set-style', style);
        },
    });
    rows.setEmpty(say('styles.none-declared'));
    // A right click chooses the row it is on before the menu opens for it.
    rows.addEventListener(
        'contextmenu',
        (event) => {
            const row = (event.target as Element).closest<HTMLElement>('[role=option]');
            if (row) rows.selected = row.dataset.testKey!;
        },
        true,
    );
    const items = () => {
        const key = rows.selected;
        const local = localItems(ui, error, key);
        return rowItems(key, [...local, preset], (id, style) => void run(id, style));
    };
    contextMenu(rows, 'Style', items, { test: 'styles.menu' });
    let shown = '';
    const show = (styles: readonly Style[]) => {
        const next = styleRows(styles);
        const key = next.map((r) => `${r.key}\t${r.label}\t${r.detail}`).join('\n');
        if (key === shown) return;
        shown = key;
        rows.setRows(next);
    };
    const unwatch = [
        ui.store.watch(stylesOf, show),
        // Another document's refusal is not this one's.
        ui.store.watch(
            (s) => s.session.document,
            () => (error.textContent = ''),
        ),
    ];
    show(stylesOf(ui.store.get()));
    return {
        list: rows,
        create,
        error,
        count: () => stylesOf(ui.store.get()).filter((s) => s.id !== DOCUMENT_STYLE).length,
        destroy: () => unwatch.forEach((stop) => stop()),
    };
}
