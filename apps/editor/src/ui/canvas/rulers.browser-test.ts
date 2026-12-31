// The rulers over the page view (rulers.ts): a page wider than the view keeps its place as they
// come and go, scrolls out from under the left one, and a place scrolled to stands clear of both; an
// edited page put in the place of the one measured, a scroll and a keystroke draw nothing again.
import pageCss from '../../../../../app/evaluated_preview.css?text';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import { clearView } from './page_scale';
import { createRulers } from './rulers';

const DEPTH = 18;

/** The document pane in `root` with `width` by 800 pixels of one page in its frame, and its rulers
 * as `on` says; `hidden`, made before the pane is shown. */
async function shown(root: HTMLElement, width: number, on: boolean, hidden = false) {
    const pane = document.createElement('section');
    Object.assign(pane.style, { position: 'relative', width: '500px', height: '350px' });
    const frame = document.createElement('iframe');
    frame.id = 'native-frame';
    Object.assign(frame.style, { border: '0', width: '100%', height: '100%' });
    pane.append(frame);
    root.append(pane);
    const drawn = new Promise((done) => frame.addEventListener('load', done, { once: true }));
    frame.srcdoc = `<!doctype html><html data-litryn-editor><head><style>${pageCss}</style></head><body><main><article id="document"><section data-page style="width:${width}px"><svg class="page" viewBox="0 0 3 8" style="display:block;width:${width}px;height:800px"></svg></section></article></main></body></html>`;
    await drawn;
    const view = frame.contentWindow!,
        doc = view.document;
    const { store, writers } = createStore(initialState());
    const set = (design: boolean) =>
        writers.workspace.set({ rulers: { ...store.get().workspace.rulers, design } });
    set(on);
    pane.hidden = hidden;
    const rulers = createRulers({ store } as unknown as UiContext, pane);
    pane.hidden = false;
    const steps = () =>
        new Promise((done) =>
            view.requestAnimationFrame(() => view.requestAnimationFrame(() => done(null))),
        );
    await steps();
    return {
        view,
        writers,
        set,
        steps,
        rulers,
        doc,
        /** Draws the page that wide, half again as high as the view. */
        sized(width: number) {
            const { style } = doc.querySelector('section')!;
            style.width = `${width}px`;
            Object.assign(doc.querySelector<SVGElement>('svg.page')!.style, {
                width: `${width}px`,
                height: '525px',
            });
        },
        pane,
        page: () => doc.querySelector('svg.page')!.getBoundingClientRect(),
        canvases: () => [...pane.querySelectorAll('canvas')],
    };
}

test('a page wider than the view keeps its place as the rulers come and go, and scrolls out from under them', async (root) => {
    const s = await shown(root, 900, false);
    try {
        s.view.scrollTo(150, 100);
        const { left, top } = s.page();
        for (const on of [true, false, true]) {
            s.set(on);
            await s.steps();
            assert.equal(s.page().left, left, `${on ? 'on' : 'off'}: across`);
            assert.equal(s.page().top, top, `${on ? 'on' : 'off'}: down`);
        }
        s.view.scrollTo(0, 0);
        assert.equal(s.page().left, DEPTH, 'scrolled to its left edge it stands beside the ruler');
        const clear = clearView(s.doc);
        assert.equal(clear.left, DEPTH, 'what the left ruler covers of the view');
        assert.equal(clear.top, DEPTH, 'and the top one');
        s.doc.querySelector('section')!.scrollIntoView({ block: 'start' });
        assert.equal(s.page().top, DEPTH, 'a page scrolled to stands below the ruler');
        s.set(false);
        await s.steps();
        s.view.scrollTo(0, 0);
        assert.equal(s.page().left, 0, 'without them it reaches the edge of the view');
    } finally {
        s.rulers.destroy();
    }
});

test('a page nearly as wide as the view stands clear of the left ruler, back in its middle without it', async (root) => {
    const s = await shown(root, 300, false);
    try {
        s.sized(s.doc.documentElement.clientWidth - 30);
        assert.equal(s.page().left, 15, 'in the middle of the view');
        s.set(true);
        await s.steps();
        assert.equal(s.page().left, DEPTH, 'clear of the ruler');
        s.set(false);
        await s.steps();
        assert.equal(s.page().left, 15, 'back in the middle');
    } finally {
        s.rulers.destroy();
    }
});

test('rulers made while their pane is hidden stand in it once it is shown', async (root) => {
    const s = await shown(root, 900, true, true);
    try {
        assert.equal(clearView(s.doc).left, DEPTH, 'what the left ruler covers of the view');
        assert.equal(s.page().left, 0, 'under which the page keeps its place');
        s.view.scrollTo(0, 0);
        assert.equal(s.page().left, DEPTH, 'until it is scrolled to its left edge');
    } finally {
        s.rulers.destroy();
    }
});

test('a pane made smaller holds its rulers before they are drawn for its size', async (root) => {
    const s = await shown(root, 300, true);
    try {
        Object.assign(s.pane.style, { width: '250px', height: '200px' });
        const pane = s.pane.getBoundingClientRect();
        const ends = () =>
            s.canvases().map((canvas) => canvas.parentElement!.getBoundingClientRect());
        for (const [when, wait] of [
            ['at once', false],
            ['and once drawn', true],
        ] as const) {
            if (wait) await s.steps();
            const [top, left] = ends();
            assert.ok(top!.right <= pane.right, `${when}: the top one ends at ${top!.right}`);
            assert.ok(left!.bottom <= pane.bottom, `${when}: the left one at ${left!.bottom}`);
        }
        assert.ok(ends()[0]!.width > 200, 'as long as the view');
    } finally {
        s.rulers.destroy();
    }
});

/** What `act` asks of the style of what stands in `root`, and of its layout where something written
 * there waits to be laid out: another node or attribute since the last thing asked. */
async function asked(root: HTMLElement, act: () => Promise<unknown>) {
    const reads: string[] = [];
    const written = new MutationObserver(() => {});
    written.observe(root, { subtree: true, childList: true, attributes: true });
    const note = (name: string, of: Element) => {
        if (!root.contains(of)) return;
        const waits = written.takeRecords().length > 0;
        if (waits || name === 'style') reads.push(waits ? `${name}, written` : name);
    };
    const { getComputedStyle } = window;
    window.getComputedStyle = (of, ...more) => {
        note('style', of);
        return getComputedStyle.call(window, of, ...more);
    };
    const sizes = [
        [Element.prototype, 'clientWidth'],
        [Element.prototype, 'clientHeight'],
        [HTMLElement.prototype, 'offsetWidth'],
        [HTMLElement.prototype, 'offsetHeight'],
    ] as const;
    const before = sizes.map(([of, name]) => Object.getOwnPropertyDescriptor(of, name)!);
    for (const [i, [of, name]] of sizes.entries())
        Object.defineProperty(of, name, {
            ...before[i],
            get(this: Element) {
                note(name, this);
                return before[i]!.get!.call(this) as number;
            },
        });
    try {
        await act();
    } finally {
        window.getComputedStyle = getComputedStyle;
        for (const [i, [of, name]] of sizes.entries()) Object.defineProperty(of, name, before[i]!);
        written.disconnect();
    }
    return reads.join('; ');
}

test('the rulers ask how they look before they are drawn, again for another theme alone', async (root) => {
    let s!: Awaited<ReturnType<typeof shown>>;
    const come = await asked(root, async () => (s = await shown(root, 300, true)));
    try {
        assert.equal(come, 'style', 'as they come');
        const drawn = async (act: () => void) => {
            const [was] = s.canvases().map((canvas) => canvas.width);
            const reads = await asked(root, async () => {
                act();
                await s.steps();
            });
            return [reads, s.canvases()[0]!.width !== was];
        };
        const smaller = await drawn(() => Object.assign(s.pane.style, { width: '250px' }));
        assert.equal(smaller.join(), ',true', 'drawn for another size of the view');
        const dark = await drawn(() => s.writers.workspace.set({ theme: 'dark' }));
        assert.equal(dark.join(), 'style,false', 'and for another theme');
    } finally {
        s.rulers.destroy();
    }
});

test('the rulers are drawn again only for another scale, theme or size of the view', async (root) => {
    const s = await shown(root, 300, true);
    // A canvas drawn again loses what is put in its corner.
    const mark = () => {
        for (const canvas of s.canvases()) {
            const g = canvas.getContext('2d')!;
            g.setTransform(1, 0, 0, 1, 0, 0);
            g.clearRect(0, 0, 1, 1);
            g.fillStyle = '#0f0';
            g.fillRect(0, 0, 1, 1);
        }
    };
    const kept = () =>
        s
            .canvases()
            .map(
                (canvas) =>
                    canvas.getContext('2d')!.getImageData(0, 0, 1, 1).data.join() === '0,255,0,255',
            )
            .join();
    try {
        mark();
        assert.equal(kept(), 'true,true', 'marked');
        const publication = (id: string) =>
            s.writers.publication.set({ id, generation: id, revision: id, current: true });
        const section = s.doc.querySelector('section')!;
        section.replaceChildren(section.firstElementChild!.cloneNode(true));
        publication('2');
        await s.steps();
        assert.equal(kept(), 'true,true', 'an edited page in the place of the one before');
        s.view.scrollTo(0, 60);
        await s.steps();
        assert.equal(kept(), 'true,true', 'a scroll');
        s.writers.workspace.set({ theme: 'dark' });
        await s.steps();
        assert.equal(kept(), 'false,false', 'another theme');
        mark();
        s.sized(150);
        publication('3');
        await s.steps();
        assert.equal(kept(), 'false,false', 'another scale');
    } finally {
        s.rulers.destroy();
    }
});
