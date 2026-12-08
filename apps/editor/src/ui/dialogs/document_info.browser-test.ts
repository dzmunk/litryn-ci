import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { createDocumentInfo } from './document_info';

test('Document Info shows what the document is, read-only, and follows it while open', async () => {
    const { store, writers } = createStore(initialState());
    const ui = { store, events: createEvents() } as unknown as UiContext;
    writers.session.set({
        name: 'Field Notes.litryn',
        kind: 'Publication',
        encoding: 'UTF-8 BOM · inserted CRLF',
        problems: { errors: 1, warnings: 2 },
        history: { cursor: 3, steps: 3, truncated: 0 },
    });
    const info = createDocumentInfo(ui);
    info.open();
    const dialog = document.querySelector<HTMLDialogElement>('[data-test="document-info.dialog"]')!;
    const value = (hook: string) =>
        dialog.querySelector<HTMLInputElement>(`[data-test="${hook}"] input`)!;
    try {
        assert.ok(dialog.open, 'open');
        assert.equal(value('document-info.name').value, 'Field Notes.litryn', 'name');
        assert.equal(value('document-info.kind').value, 'Publication', 'kind');
        assert.equal(
            value('document-info.encoding').value,
            'UTF-8 BOM · inserted CRLF',
            'encoding',
        );
        assert.equal(value('document-info.problems').value, '1 error, 2 warnings', 'problems');
        assert.equal(value('document-info.history').value, '3', 'Undo steps');
        assert.ok(value('document-info.name').readOnly, 'read-only');
        writers.session.set({ name: 'Renamed.litryn' });
        await new Promise((resolve) => setTimeout(resolve, 0));
        assert.equal(value('document-info.name').value, 'Renamed.litryn', 'follows the session');
    } finally {
        dialog.close();
        dialog.remove();
    }
});
