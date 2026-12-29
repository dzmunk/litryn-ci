// The dialogs that load when first wanted (docs/EDITOR_APP.md "Browser app structure"): Edit Style
// and New Style, Insert › Reference… and Date…, and File › Document Info….
import type { DatePick, ReferencePick } from '../state/events';
import type { UiContext } from '../ui/shell/context';
import { heldPart, loadPart } from '../state/code_parts';

/** The dialogs an insert asks with: Reference…, Date… and an insert's question. */
function mountInsertDialogs(events: UiContext['events']) {
    // Insert › Reference… and Page Reference… load their dialog when first wanted.
    const references = heldPart(() =>
        loadPart(() => import('../ui/dialogs/reference_picker')).then((m) =>
            m.createReferencePicker(),
        ),
    );
    events.on(
        'pick-reference',
        (pick: ReferencePick) => void references().then((d) => d.open(pick)),
    );
    // Insert › Date… loads its dialog when first wanted.
    const dates = heldPart(() =>
        loadPart(() => import('../ui/dialogs/date_picker')).then((m) => m.createDatePicker()),
    );
    events.on('pick-date', (pick: DatePick) => void dates().then((d) => d.open(pick)));
    // An insert's question (Link…'s address, Table…'s size) loads its dialog when first wanted.
    const asks = heldPart(() =>
        loadPart(() => import('../ui/dialogs/ask_value')).then((m) => m.createAskValue()),
    );
    events.on('ask-value', (ask) => void asks().then((d) => d.open(ask)));
}

// The Edit Style and New Style dialogs load when first wanted; the style Edit Style shows is read
// at each revision while it is open.
export function mountDialogs(ui: UiContext, readStyle: (style: string) => void) {
    const { store, events } = ui;
    const editor = heldPart(() =>
        loadPart(() => import('../ui/dialogs/edit_style')).then((m) => m.createEditStyle(ui)),
    );
    store.watch(
        (s) => s.workspace.editingStyle,
        (style) => {
            if (style) void editor();
        },
    );
    store.watch(
        (s) =>
            [
                s.workspace.editingStyle,
                s.session.revision,
                s.session.pending,
                s.model.publishing?.key.revision,
                s.model.publishing?.key.libraryGeneration,
            ].join('\n'),
        () => {
            const style = store.get().workspace.editingStyle;
            if (style) readStyle(style);
        },
    );
    mountInsertDialogs(events);
    const info = heldPart(() =>
        loadPart(() => import('../ui/dialogs/document_info')).then((m) => m.createDocumentInfo(ui)),
    );
    events.on('open-dialog', (name) => {
        if (name === 'document-info') void info().then((d) => d.open());
    });
    const creator = heldPart(() =>
        loadPart(() => import('../ui/dialogs/new_style')).then((m) => m.createNewStyle(ui)),
    );
    events.on('open-dialog', (name) => {
        if (name !== 'new-style' && name !== 'new-style-from-selection') return;
        void creator().then((d) => d.open(name === 'new-style-from-selection'));
    });
}
