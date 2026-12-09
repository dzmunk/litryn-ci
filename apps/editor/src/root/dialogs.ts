// The dialogs that load when first wanted (docs/EDITOR_APP.md "Browser app structure"): Edit Style
// and New Style, Insert › Reference…, and File › Document Info….
import type { ReferencePick } from '../state/events';
import type { UiContext } from '../ui/shell/context';

// The Edit Style and New Style dialogs load when first wanted; the style Edit Style shows is read
// at each revision while it is open.
export function mountDialogs(ui: UiContext, readStyle: (style: string) => void) {
    const { store, events } = ui;
    let editor: Promise<unknown> | null = null;
    store.watch(
        (s) => s.workspace.editingStyle,
        (style) => {
            if (style)
                editor ??= import('../ui/dialogs/edit_style').then((m) => m.createEditStyle(ui));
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
    // Insert › Reference… and Page Reference… load their dialog when first wanted.
    let references: Promise<{ open(pick: ReferencePick): void }> | null = null;
    events.on('pick-reference', (pick) => {
        references ??= import('../ui/dialogs/reference_picker').then((m) =>
            m.createReferencePicker(),
        );
        void references.then((d) => d.open(pick));
    });
    let info: Promise<{ open(): void }> | null = null;
    events.on('open-dialog', (name) => {
        if (name !== 'document-info') return;
        info ??= import('../ui/dialogs/document_info').then((m) => m.createDocumentInfo(ui));
        void info.then((d) => d.open());
    });
    let creator: Promise<{ open(fromSelection: boolean): void }> | null = null;
    events.on('open-dialog', (name) => {
        if (name !== 'new-style' && name !== 'new-style-from-selection') return;
        creator ??= import('../ui/dialogs/new_style').then((m) => m.createNewStyle(ui));
        void creator.then((d) => d.open(name === 'new-style-from-selection'));
    });
}
