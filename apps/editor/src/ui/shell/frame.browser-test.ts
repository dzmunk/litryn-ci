// The document pane round its page frame (frame.css), without the rulers and with them laid over it
// (ui/canvas/rulers.ts): the frame fills the pane and its page keeps its place either way, and
// nothing in the pane has a colour that neither the pasteboard, as the engine's stylesheet draws the
// frame's document, nor a ruler has.
import pageCss from '../../../../../app/evaluated_preview.css?text';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { createRulers } from '../canvas/rulers';
import type { UiContext } from './context';
import { createWorkspaceFrame } from './frame';

const PAGE = { width: 300, height: 400 };

/** The pane as index.html writes it in `root`: its page frame, whose document is drawn by the
 * engine's stylesheet as the editor's are, with one page `zoom` times its size, and the message of a
 * document without pages. */
async function pane(root: HTMLElement, zoom = 1) {
    const pane = document.createElement('section');
    pane.id = 'document-pane';
    Object.assign(pane.style, { width: '500px', height: '350px' });
    const frame = document.createElement('iframe');
    frame.id = 'native-frame';
    const empty = document.createElement('div');
    empty.id = 'empty-state';
    empty.textContent = 'This source places nothing, so it has no pages.';
    empty.hidden = true;
    pane.append(frame, empty);
    root.append(pane);
    const drawn = new Promise((done) => frame.addEventListener('load', done, { once: true }));
    const [width, height] = [PAGE.width * zoom, PAGE.height * zoom];
    frame.srcdoc = `<!doctype html><html data-litryn-editor><head><style>${pageCss}</style></head><body><main><article id="document"><section data-page style="width:${width}px"><svg class="page" viewBox="0 0 3 4" style="display:block;width:${width}px;height:${height}px"></svg></section></article></main></body></html>`;
    await drawn;
    const view = frame.contentWindow!;
    const page = view.document.querySelector('svg.page')!;
    /** Two of the frame's steps: what is asked of one is done, and drawn. */
    const steps = () =>
        new Promise((done) =>
            view.requestAnimationFrame(() => view.requestAnimationFrame(() => done(null))),
        );
    return { pane, frame, empty, view, page, steps };
}
type Pane = Awaited<ReturnType<typeof pane>>;

/** `element`'s box in the pane: left, top, right, bottom. */
function boxIn({ pane }: Pane, element: Element) {
    const [at, box] = [pane.getBoundingClientRect(), element.getBoundingClientRect()];
    return [box.left - at.left, box.top - at.top, box.right - at.left, box.bottom - at.top].join();
}

const rulersOf = ({ pane }: Pane) =>
    [...pane.querySelectorAll<HTMLElement>('.rulers')].filter((ruler) => !ruler.hidden);

/** Runs `check` in the light theme and the dark one, the workspace's frame written on the page. */
async function inBothThemes(
    root: HTMLElement,
    check: (theme: string, ui: UiContext, set: (rulers: boolean) => void) => Promise<void>,
) {
    const { store, writers } = createStore(initialState());
    const ui = { store } as unknown as UiContext;
    const view = document.documentElement;
    const shell = createWorkspaceFrame(ui, root, view);
    const set = (design: boolean) =>
        writers.workspace.set({ rulers: { ...store.get().workspace.rulers, design } });
    try {
        for (const theme of ['light', 'dark'] as const) {
            writers.workspace.set({ theme });
            // The store tells its watchers after the task's writes.
            await new Promise<void>((done) => queueMicrotask(done));
            assert.equal(view.dataset.theme, theme, `${theme}: the theme chosen`);
            await check(theme, ui, set);
        }
    } finally {
        shell.destroy();
        root.removeAttribute('data-rulers');
        for (const name of ['data-theme', 'data-caret', 'data-caret-motion'])
            view.removeAttribute(name);
    }
}

test('without the rulers the page frame fills its pane, both in the pasteboard’s colour in either theme', async (root) => {
    const shown = await pane(root);
    const ink: string[] = [];
    await inBothThemes(root, async (theme) => {
        const colour = shown.view.getComputedStyle(shown.view.document.body).backgroundColor;
        assert.equal(boxIn(shown, shown.frame), '0,0,500,350', `${theme}: the frame, edge to edge`);
        for (const [element, what] of [
            [shown.pane, 'the pane, round the message of a document without pages'],
            [shown.frame, 'the frame, until its document is drawn'],
        ] as const)
            assert.equal(
                getComputedStyle(element).backgroundColor,
                colour,
                `${theme}: ${what}, as the frame's document`,
            );
        shown.empty.hidden = false;
        ink.push(getComputedStyle(shown.empty).color);
        shown.empty.hidden = true;
    });
    assert.equal(ink[1], ink[0], 'a document without pages says so in the same ink on it');
});

test('the rulers lie over the frame’s top and left edges in the theme’s colours and move nothing', async (root) => {
    const shown = await pane(root);
    let rulers: ReturnType<typeof createRulers> | null = null;
    try {
        await inBothThemes(root, async (theme, ui, set) => {
            set(false);
            rulers ??= createRulers(ui, shown.pane);
            await shown.steps();
            assert.equal(rulersOf(shown).length, 0, `${theme}: none while they are off`);
            const page = shown.page.getBoundingClientRect().left;
            set(true);
            await shown.steps();
            const [corner, top, left] = rulersOf(shown);
            const { clientWidth: width, clientHeight: height } =
                shown.view.document.documentElement;
            assert.equal(boxIn(shown, corner!), '0,0,18,18', `${theme}: the corner`);
            assert.equal(boxIn(shown, top!), `18,0,${width},18`, `${theme}: along the top`);
            assert.equal(boxIn(shown, left!), `0,18,18,${height}`, `${theme}: down the left`);
            assert.equal(boxIn(shown, shown.frame), '0,0,500,350', `${theme}: the frame as it was`);
            assert.equal(
                shown.page.getBoundingClientRect().left,
                page,
                `${theme}: its page where it was`,
            );
            const probe = document.createElement('i');
            probe.style.background = 'var(--c-panel)';
            root.append(probe);
            const panel = getComputedStyle(probe).backgroundColor;
            probe.remove();
            for (const strip of [top!, left!]) {
                assert.equal(getComputedStyle(strip).backgroundColor, panel, `${theme}: a panel's`);
                const canvas = strip.querySelector('canvas')!;
                const { data } = canvas
                    .getContext('2d')!
                    .getImageData(0, 0, canvas.width, canvas.height);
                assert.ok(
                    data.some((part) => part > 0),
                    `${theme}: its ticks are drawn`,
                );
            }
            set(false);
            await shown.steps();
            assert.equal(rulersOf(shown).length, 0, `${theme}: turned off, gone`);
            assert.equal(shown.page.getBoundingClientRect().left, page, `${theme}: the page stays`);
        });
    } finally {
        (rulers as ReturnType<typeof createRulers> | null)?.destroy();
    }
});

test('the notice over the page keeps its place as the rulers come, the one above over its top strip', async (root) => {
    const shown = await pane(root);
    const notice = document.createElement('div');
    notice.id = 'stale-banner';
    const button = document.createElement('button');
    button.textContent = 'Trust and run this document';
    notice.append(button);
    shown.pane.prepend(notice);
    await inBothThemes(root, async (theme, ui, set) => {
        set(true);
        await shown.steps();
        const before = boxIn(shown, button);
        const rulers = createRulers(ui, shown.pane);
        try {
            await shown.steps();
            const top = rulersOf(shown)[1]!;
            assert.equal(boxIn(shown, button), before, `${theme}: its button stays`);
            const at = shown.pane.getBoundingClientRect();
            const [over, under] = [9, 27].map((y) =>
                document.elementFromPoint(at.left + 9 + 18, at.top + y),
            );
            assert.ok(top.contains(over!), `${theme}: the ruler above is shown whole`);
            assert.ok(notice.contains(under!), `${theme}: the notice under it`);
            assert.ok(
                notice.contains(document.elementFromPoint(at.left + 9, at.top + 27)),
                `${theme}: over the ruler beside it`,
            );
            set(false);
            await shown.steps();
            assert.equal(
                button.getBoundingClientRect().top - at.top,
                Number(before.split(',')[1]) - 18,
                `${theme}: at the top without the rulers`,
            );
        } finally {
            rulers.destroy();
            for (const ruler of shown.pane.querySelectorAll('.rulers')) ruler.remove();
        }
    });
});
