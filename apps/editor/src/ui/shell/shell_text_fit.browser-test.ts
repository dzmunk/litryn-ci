// No text of the shell is cut short in a window 1280, 1440 or 1920 pixels wide (EDITOR_APP "Size,
// naming and styles"): the status bar's every hint and each example's message, in whole sentences;
// the Pages panel's heads, a text flow's in two lines at most with its count whole; Properties'
// head for each kind of subject, with its Find field. Each stands as wide as a window that wide
// makes it. A text wider than its box, or an empty field's placeholder wider than the field, is
// cut; only a field's own value may scroll.
import type { PublishingState } from '../../protocol';
import { say } from '../../messages/say';
import { createEvents } from '../../state/events';
import { initialState, type ObjectSubject, type Subject } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { cutTexts, faces, painted, settle, tokenAt, WIDTHS } from '../../testing/text_fit';
import { make } from '../kit/dom';
import { examples } from '../dialogs/example_catalogue';
import { pageRow, placesByPage } from '../pages/page_row';
import type { PageThumbnails } from '../pages/page_thumbnails';
import { createPropertiesFrame } from '../properties/properties_frame';
import type { UiContext } from './context';
import './left_panel.css';
import { showNotice } from './notice';
import { createStatusBar } from './status_bar';

const cut = (seen: string) => seen.startsWith('cut');

/** Whether each sentence of `item` stands whole within its lines, or is unseen: drawn clear, or
 * wholly below them. */
function wholeSentences(item: Element) {
    const lines = item.querySelector('.status-bar__lines')!.getBoundingClientRect();
    return [...item.querySelectorAll('.status-bar__sentence')].map((sentence) => {
        const r = sentence.getBoundingClientRect();
        if (getComputedStyle(sentence).opacity === '0' || r.top >= lines.bottom - 0.5)
            return 'unseen';
        if (r.bottom <= lines.bottom + 0.5 && r.right <= lines.right + 0.5) return 'shown';
        const past = [r.right - lines.right, r.bottom - lines.bottom].map((n) => n.toFixed(1));
        return `cut (${past.join(', ')} past its lines ${lines.width.toFixed(1)} wide)`;
    });
}

function statusBar() {
    const { store, writers } = createStore(initialState());
    const commands = {
        run: () => undefined,
        title: () => '',
        disabled: () => '',
        present: () => ({ shortcut: '' }),
    };
    const events = createEvents();
    const ui = { store, events, commands } as unknown as UiContext;
    return { bar: createStatusBar(ui), events, writers, store };
}

/** Each tool's hint, then those of an object in text chosen with the Text tool, by what shows it. */
function hintsOf({ events, writers, store }: ReturnType<typeof statusBar>) {
    const nothing = { ...store.get().selection };
    const hints: [string, () => void][] = ['text', 'select', 'crop', 'rectangle'].map((tool) => [
        tool,
        () => {
            writers.selection.set(nothing);
            events.emit('tool-shown', tool);
        },
    ]);
    for (const free of [true, false])
        hints.push([
            free ? 'a free object in text' : 'an object in its line',
            () => {
                events.emit('tool-shown', 'text');
                const textObjects = { key: null, objects: [{ story: 's', figure: 'f', free }] };
                writers.model.set({ textObjects } as never);
                writers.selection.set({
                    ...store.get().selection,
                    subject: { kind: 'in-text', key: 's f' } as never,
                });
            },
        ]);
    return hints;
}

test('the status bar shows each hint and message in whole sentences, none cut, at each width', async (root) => {
    await faces();
    const status = statusBar();
    const { bar } = status;
    root.append(bar.root);
    const part = (test: string) => bar.root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
    // A long document's page, as the bar shows it.
    part('status.page').textContent = 'Page 118 of 120';
    const hint = part('status.hint');
    const notice = part('status.notice');
    const hints = hintsOf(status);
    try {
        for (const width of WIDTHS) {
            root.style.width = `${width}px`;
            // Each hint alone in the bar, as it is until a message comes.
            showNotice(notice, '', 'confirmation', null, root);
            for (const [name, show] of hints) {
                show();
                await painted();
                const at = `${name} at ${width}`;
                assert.equal(cutTexts(bar.root).join('; '), '', `${at}: nothing cut`);
                const shown = wholeSentences(hint);
                assert.ok(!shown.some(cut), `${at}: whole sentences only, ${shown}`);
                assert.equal(shown[0], 'shown', `${at}: its first sentence shows`);
            }
            // Each example's message beside the last hint: the two share the room, each in its whole
            // sentences, the hint fitted anew as the message takes its part.
            for (const example of examples) {
                const text = say('editor.try-this', { hint: example.tryThis });
                showNotice(notice, text, 'confirmation', null, root);
                await painted();
                const at = `${example.name} at ${width}`;
                assert.equal(notice.textContent, text, `${at}: the message reads as written`);
                assert.equal(cutTexts(bar.root).join('; '), '', `${at}: nothing cut`);
                const shown = wholeSentences(notice);
                assert.ok(!shown.some(cut), `${at}: whole sentences only, ${shown}`);
                assert.equal(shown[0], 'shown', `${at}: "Try this:" shows`);
                const beside = wholeSentences(hint);
                assert.ok(!beside.some(cut), `${at}: the hint beside it whole, ${beside}`);
            }
        }
    } finally {
        bar.destroy();
    }
});

const inch = { numerator: '1', denominator: '1' };
const page = (id: string, flow: number | null) => ({
    ...{ id, width: inch, height: inch, flow, written: null, occurrence: 1, label: '' },
    ...{ side: null, opening: null, spread: null },
});
const none = { add: () => undefined } as unknown as PageThumbnails;
/** The lines the words of `e` stand on. */
function lines(e: Element) {
    const words = document.createRange();
    words.selectNodeContents(e);
    return new Set([...words.getClientRects()].map((r) => Math.round(r.top))).size;
}

test('the Pages panel’s heads take two lines at most, a text flow’s count whole, at each width', async (root) => {
    await faces();
    // A designed page, then text flows of one page and of twelve.
    const pages = [page('cover', null), page('@p1', 0), page('@p2', 1)];
    for (let n = 3; n < 15; n++) pages.push(page(`@p${n}`, 2));
    const graph = {
        pages,
        flows: [{ id: 'tide-notes' }, { id: 'report' }, { id: 'chapter-one' }],
        ...{ frames: [], images: [], graphics: [] },
    } as unknown as PublishingState;
    // The panel as the editor builds it: a tab of the left panel, its list in a part of the tab.
    const panel = make('aside');
    panel.id = 'pages-panel';
    panel.style.height = '600px';
    const tabs = make('div', 'left-panel__tabs');
    const tab = make('div');
    tab.setAttribute('role', 'tabpanel');
    const part = make('div');
    const list = make('ol');
    list.id = 'page-list';
    const places = placesByPage(graph);
    list.append(
        ...graph.pages.map(
            (_, index) => pageRow(graph, index, places[index]!, () => null, none).li,
        ),
    );
    part.append(list);
    tab.append(part);
    tabs.append(tab);
    panel.append(tabs);
    root.append(panel);
    for (const width of WIDTHS) {
        panel.style.setProperty('--col-left', tokenAt('--col-left', width));
        assert.equal(cutTexts(panel).join('; '), '', `at ${width}: nothing cut`);
        const heads = [...panel.querySelectorAll('button.page-row__group')];
        assert.equal(heads.length, 3, `at ${width}: each text flow has its head`);
        for (const head of heads) {
            const words = head.querySelector('span')!;
            const at = `${head.textContent} at ${width}`;
            assert.ok(lines(words) <= 2, `${at}: two lines at most, not ${lines(words)}`);
            const last = words.lastChild!;
            const count = document.createRange();
            count.setStart(last, last.textContent!.search(/[0-9]/));
            count.setEnd(last, last.textContent!.length);
            assert.equal(count.getClientRects().length, 1, `${at}: its count is whole`);
        }
    }
});

test('Properties’ head shows its words and its Find field’s whole for each subject, at each width', async (root) => {
    await faces();
    const { store, writers } = createStore(initialState());
    const commands = { run: async () => ({ kind: 'ok' }) };
    const ui = { store, events: createEvents(), commands } as unknown as UiContext;
    writers.session.set({ document: '1', revision: '1' });
    const pages = Array.from({ length: 120 }, (_, n) => ({
        ...{ id: `p${n}`, flow: null, numbering: null, start: null },
    }));
    const graph = { version: 1, outcome: 0, pages, flows: [] };
    const key = { document: '1', revision: '1', publication: '1' };
    writers.model.set({ publishing: { key, graph: graph as never } });
    const frame = createPropertiesFrame(ui, []);
    const panel = make('aside');
    panel.id = 'publishing-panel';
    panel.style.height = '600px';
    const body = make('div');
    body.id = 'properties-body';
    body.append(frame.header, frame.root);
    panel.append(body);
    root.append(panel);
    // The page far into the document, then each kind of object on it, and text.
    const kinds = ['Text frame', 'Image', 'Rectangle', 'Ellipse', 'Line', 'Group', 'Table'];
    const objects = kinds.map(
        (what): ObjectSubject => ({ kind: 'object', key: 'k', what, page: 118, publication: '1' }),
    );
    const subjects: Subject[] = [{ kind: 'nothing' }, ...objects, { kind: 'text', page: true }];
    try {
        for (const width of WIDTHS) {
            panel.style.setProperty('--col-right', tokenAt('--col-right', width));
            for (const subject of subjects) {
                writers.selection.set({ ...store.get().selection, page: 'p118', subject });
                await settle();
                const at = `${frame.header.textContent} at ${width}`;
                assert.equal(cutTexts(panel).join('; '), '', `${at}: nothing cut`);
            }
        }
    } finally {
        frame.destroy();
    }
});

/** The element `find` gives once it gives one: the whole text's part loads at the first press. */
async function found<T>(find: () => T | null | undefined): Promise<T> {
    for (let tries = 0; tries < 100; tries++) {
        const it = find();
        if (it) return it;
        await settle();
    }
    throw Error('never shown');
}

test('a press on the hint or a message opens its whole text, at a phone’s width too', async (root) => {
    await faces();
    const { bar, events } = statusBar();
    root.append(bar.root);
    const part = (test: string) => bar.root.querySelector<HTMLElement>(`[data-test="${test}"]`)!;
    const whole = () =>
        document.body.querySelector<HTMLElement>('[data-test="status.whole-text"]:not([hidden])');
    try {
        // A phone's width: no sentence of the Select tool's hint fits, its press stays.
        root.style.width = '360px';
        events.emit('tool-shown', 'select');
        await settle();
        const press = part('status.hint').querySelector('button')!;
        const box = press.getBoundingClientRect();
        assert.ok(press.checkVisibility() && box.width > 0, 'the press is in the bar');
        assert.ok(box.right <= bar.root.getBoundingClientRect().right, 'within the bar');
        press.click();
        const panel = await found(whole);
        assert.equal(panel.textContent, press.textContent, 'its whole text');
        assert.equal(press.getAttribute('aria-expanded'), 'true', 'the press says it is open');
        press.focus();
        press.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
        assert.ok(!whole(), 'Escape closes it');
        assert.equal(document.activeElement, press, 'the keyboard back on the press');
        // A refusal in the bar is read whole: a press on it or in its text leaves it.
        root.style.width = '1280px';
        const notice = part('status.notice');
        const refused =
            'That cannot go there. A text frame holds text alone; draw a shape beside it.';
        showNotice(notice, refused, 'refusal', null, root);
        const own = notice.querySelector('button')!;
        own.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
        own.click();
        const text = await found(whole);
        assert.equal(text.textContent, refused, 'the refusal’s whole text');
        text.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
        assert.ok(!notice.hidden && !!whole(), 'a press in its text leaves both');
        // A press elsewhere is the person acting again: the refusal and its text go.
        root.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
        assert.ok(notice.hidden && !whole(), 'a press elsewhere takes both away');
    } finally {
        bar.destroy();
    }
});
