// The dialogs that load when first wanted (docs/EDITOR_APP.md "Browser app structure"): Edit Style
// and New Style, Insert › Reference… and Date…, and File › Document Info….
import type { AskValue, DatePick, ReferencePick } from '../state/events';
import type { UiContext } from '../ui/shell/context';
import { loadPart } from '../state/code_parts';

/** The dialogs an insert asks with: Reference…, Date… and an insert's question. */
function mountInsertDialogs(events: UiContext['events']) {
    // Insert › Reference… and Page Reference… load their dialog when first wanted.
    let references: Promise<{ open(pick: ReferencePick): void }> | null = null;
    events.on('pick-reference', (pick) => {
        references ??= loadPart(() => import('../ui/dialogs/reference_picker')).then((m) =>
            m.createReferencePicker(),
        );
        void references.then((d) => d.open(pick));
    });
    // Insert › Date… loads its dialog when first wanted.
    let dates: Promise<{ open(pick: DatePick): void }> | null = null;
    events.on('pick-date', (pick) => {
        dates ??= loadPart(() => import('../ui/dialogs/date_picker')).then((m) =>
            m.createDatePicker(),
        );
        void dates.then((d) => d.open(pick));
    });
    // An insert's question (Link…'s address, Table…'s size) loads its dialog when first wanted.
    let asks: Promise<{ open(ask: AskValue): void }> | null = null;
    events.on('ask-value', (ask) => {
        asks ??= loadPart(() => import('../ui/dialogs/ask_value')).then((m) => m.createAskValue());
        void asks.then((d) => d.open(ask));
    });
}

// The Edit Style and New Style dialogs load when first wanted; the style Edit Style shows is read
// at each revision while it is open.
export function mountDialogs(ui: UiContext, readStyle: (style: string) => void) {
    const { store, events } = ui;
    let editor: Promise<unknown> | null = null;
    store.watch(
        (s) => s.workspace.editingStyle,
        (style) => {
            if (style)
                editor ??= loadPart(() => import('../ui/dialogs/edit_style')).then((m) =>
                    m.createEditStyle(ui),
                );
        },
    );
    store.watch(
        (s) =>
            [
                s.workspace.editingStyle,
                s.session.revision,
                s.session.pending,
                s.model.publishing?.key.revision,
            ].join('\n'),
        () => {
            const style = store.get().workspace.editingStyle;
            if (style) readStyle(style);
        },
    );
    mountInsertDialogs(events);
    let info: Promise<{ open(): void }> | null = null;
    events.on('open-dialog', (name) => {
        if (name !== 'document-info') return;
        info ??= loadPart(() => import('../ui/dialogs/document_info')).then((m) =>
            m.createDocumentInfo(ui),
        );
        void info.then((d) => d.open());
    });
    let creator: Promise<{ open(fromSelection: boolean): void }> | null = null;
    events.on('open-dialog', (name) => {
        if (name !== 'new-style' && name !== 'new-style-from-selection') return;
        creator ??= loadPart(() => import('../ui/dialogs/new_style')).then((m) =>
            m.createNewStyle(ui),
        );
        void creator.then((d) => d.open(name === 'new-style-from-selection'));
    });
}
