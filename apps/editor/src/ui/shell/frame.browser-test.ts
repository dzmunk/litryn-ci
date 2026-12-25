// The document pane round its page frame (frame.css): the margins kept for the rulers have the
// colour of the frame's own pasteboard, as the engine's stylesheet draws the frame's document.
import pageCss from '../../../../../app/evaluated_preview.css?text';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from './context';
import { createWorkspaceFrame } from './frame';

/** The pane as index.html writes it in `root`: its page frame, whose document is drawn by the
 * engine's stylesheet as the editor's are, and the message of a document without pages. */
async function pane(root: HTMLElement) {
    const pane = document.createElement('section');
    pane.id = 'document-pane';
    const frame = document.createElement('iframe');
    frame.id = 'native-frame';
    const empty = document.createElement('div');
    empty.id = 'empty-state';
    empty.textContent = 'This source places nothing, so it has no pages.';
    pane.append(frame, empty);
    root.append(pane);
    const drawn = new Promise((done) => frame.addEventListener('load', done, { once: true }));
    frame.srcdoc = `<!doctype html><html data-litryn-editor><head><style>${pageCss}</style></head><body><main><article id="document"><section data-page></section></article></main></body></html>`;
    await drawn;
    const shown = frame.contentDocument!;
    return { pane, frame, empty, inside: shown.defaultView!.getComputedStyle(shown.body) };
}

test('beside the page frame the pane has the colour just inside it, in either theme', async (root) => {
    const { store, writers } = createStore(initialState());
    const { pane: section, frame, empty, inside } = await pane(root);
    const view = document.documentElement;
    const shell = createWorkspaceFrame({ store } as unknown as UiContext, root, view);
    const ink: string[] = [];
    try {
        for (const theme of ['light', 'dark'] as const) {
            writers.workspace.set({ theme });
            // The store tells its watchers after the task's writes.
            await new Promise<void>((done) => queueMicrotask(done));
            assert.equal(view.dataset.theme, theme, `${theme}: the theme chosen`);
            const colour = inside.backgroundColor;
            assert.equal(
                getComputedStyle(section).backgroundColor,
                colour,
                `${theme}: beside the frame as just inside it`,
            );
            assert.equal(
                getComputedStyle(frame).backgroundColor,
                colour,
                `${theme}: the frame's own until its document is drawn`,
            );
            ink.push(getComputedStyle(empty).color);
        }
        assert.equal(ink[1], ink[0], 'a document without pages says so in the same ink on it');
    } finally {
        shell.destroy();
        for (const name of ['data-theme', 'data-caret', 'data-caret-motion'])
            view.removeAttribute(name);
    }
});
