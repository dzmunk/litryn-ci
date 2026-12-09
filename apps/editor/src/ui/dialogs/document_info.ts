// File › Document Info…: what the document is, read-only: its name, its kind, the source's
// encoding and the line ending new lines get, its problems and its Undo steps. The status bar
// keeps only what changes as one works.
import { dialog } from '../kit/dialog';
import { type KitTextField, textField } from '../kit/field';
import type { EditorState } from '../../state/slices';
import type { UiContext } from '../shell/context';

type Session = EditorState['session'];
type Row = [KitTextField, (s: Session) => string];
const plural = (n: number, word: string) => `${n} ${word}${n === 1 ? '' : 's'}`;

function row(field: KitTextField, read: (s: Session) => string): Row {
    field.control.readOnly = true;
    return [field, read];
}

export function createDocumentInfo(ui: UiContext) {
    const rows = [
        row(textField({ label: 'Name', test: 'document-info.name' }), (s) => s.name),
        row(textField({ label: 'Kind', test: 'document-info.kind' }), (s) => s.kind),
        row(textField({ label: 'Encoding', test: 'document-info.encoding' }), (s) => s.encoding),
        row(
            textField({ label: 'Problems', test: 'document-info.problems' }),
            ({ problems: p }) => `${plural(p.errors, 'error')}, ${plural(p.warnings, 'warning')}`,
        ),
        row(textField({ label: 'Undo steps', test: 'document-info.history' }), (s) =>
            String(s.history.cursor),
        ),
    ];
    const frame = dialog({
        title: 'Document Info',
        test: 'document-info.dialog',
        closeTest: 'document-info.close',
        body: rows.map(([field]) => field.element),
    });
    let unwatch: (() => void) | null = null;
    frame.element.addEventListener('close', () => {
        unwatch?.();
        unwatch = null;
    });
    return {
        root: frame.element,
        open() {
            unwatch ??= ui.store.watch(
                (s) => s.session,
                (s) => {
                    for (const [field, read] of rows) field.value = read(s);
                },
            );
            frame.open();
        },
    };
}
