// Which handle has the keyboard (keyboard_note.ts): noted as the canvas syncs, kept by its key when
// its layer goes with its page or its page frame, so that the handle the next installation draws
// for its object takes it again; given up once its handle stands without the keyboard, or when a
// press on the page follows its layer's going. No focus event is read: a page without the system's
// focus is sent none (field.browser-test.ts).
import { assert, test } from '../../testing/browser_harness';
import { gestureState } from './installation';
import { followKeyboard, noteKeyboard, notePress } from './keyboard_note';

const NS = 'http://www.w3.org/2000/svg';

/** A page frame in `root` holding the handle of the page's object `lead`, that of `body 2`, an
 * object in text, and the page's text, which takes a caret. */
function frame(root: HTMLElement) {
    const iframe = document.createElement('iframe');
    root.append(iframe);
    const doc = iframe.contentDocument!;
    const svg = doc.createElementNS(NS, 'svg');
    const handle = (name: string, key: string) => {
        const layer = doc.createElementNS(NS, 'g');
        layer.setAttribute(name, key);
        layer.setAttribute('tabindex', '0');
        const box = doc.createElementNS(NS, 'rect');
        for (const [name, value] of Object.entries({ width: 20, height: 10 }))
            box.setAttribute(name, String(value));
        layer.append(box);
        svg.append(layer);
        return layer;
    };
    const lead = handle('data-publishing-object', 'lead');
    const figure = handle('data-publishing-in-text', 'body 2');
    const text = doc.createElement('div');
    text.tabIndex = 0;
    doc.body.append(svg, text);
    return { iframe, doc, svg, lead, figure, text, handle };
}

/** The note, its layer named by its key. */
const noted = (g: ReturnType<typeof gestureState>) =>
    JSON.stringify(g.keyboard ? { ...g.keyboard, layer: !!g.keyboard.layer } : null);

test('the handle with the keyboard is noted as the canvas syncs, and the handle drawn anew for its object is to have it again once its layer went', (root) => {
    const f = frame(root),
        g = gestureState(() => {});
    noteKeyboard(g, f.doc);
    assert.equal(noted(g), 'null', 'nothing has the keyboard');
    f.lead.focus();
    noteKeyboard(g, f.doc);
    assert.equal(noted(g), JSON.stringify({ key: 'lead', text: false, layer: true }), 'noted');
    // Its page drawn anew: the layer goes, the keyboard with it.
    f.lead.remove();
    noteKeyboard(g, f.doc);
    assert.equal(
        noted(g),
        JSON.stringify({ key: 'lead', text: false, layer: false }),
        'its key kept',
    );
    followKeyboard(g);
    assert.equal(g.focusFrame, 'lead', 'the next installation gives it to its handle');
    g.focusFrame = '';
    // An object in text has it again from its own handles.
    f.figure.focus();
    noteKeyboard(g, f.doc);
    f.figure.remove();
    noteKeyboard(g, f.doc);
    followKeyboard(g);
    assert.equal(g.focusFree, 'body 2', 'an object in text, from its own handles');
    assert.equal(g.focusFrame, '', "not from the select tool's");
});

test('a page frame replaced whole keeps the note by its key for the handle drawn in the new one', (root) => {
    const f = frame(root),
        g = gestureState(() => {});
    f.lead.focus();
    noteKeyboard(g, f.doc);
    // A publication shown in a page frame of its own: the old frame and its handles go together.
    const next = frame(root);
    f.iframe.remove();
    noteKeyboard(g, f.doc);
    assert.equal(
        noted(g),
        JSON.stringify({ key: 'lead', text: false, layer: false }),
        'its key kept',
    );
    followKeyboard(g);
    assert.equal(g.focusFrame, 'lead', "the new frame's handle is to have it");
});

test("the note is given up once its handle stands without the keyboard: gone to the page's text, to nothing on the page or to a control outside the page frame", (root) => {
    const f = frame(root),
        g = gestureState(() => {});
    const keyboardOn = (element: { focus(): void }) => {
        f.lead.focus();
        noteKeyboard(g, f.doc);
        element.focus();
        noteKeyboard(g, f.doc);
    };
    keyboardOn(f.text);
    assert.equal(noted(g), 'null', "the page's text took it");
    keyboardOn({ focus: () => f.lead.blur() });
    assert.equal(noted(g), 'null', 'given up to nothing on the page, its handle still there');
    const outside = document.createElement('button');
    root.append(outside);
    keyboardOn(outside);
    assert.equal(noted(g), 'null', 'a control outside the page frame took it: the frame forgets');
});

test("a press on the page after the noted handle's layer went gives the note up, but one on its object's handle drawn anew", (root) => {
    const f = frame(root),
        g = gestureState(() => {});
    // Each press on the page is told the canvas before anything drawn over it takes it.
    f.doc.addEventListener('pointerdown', (event) => notePress(g, event), true);
    const press = (on: Element) =>
        on.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true, composed: true }));
    f.lead.focus();
    noteKeyboard(g, f.doc);
    f.lead.remove();
    // The handle drawn anew for lead, which a press waits on while its graph is read.
    const again = f.handle('data-publishing-object', 'lead');
    press(again.firstElementChild!);
    assert.equal(g.keyboard?.key, 'lead', 'a press on its own handle keeps it');
    press(f.svg);
    assert.equal(noted(g), 'null', 'a press on the page, nothing having the keyboard, gives it up');
    // While the handle noted stands, what the press does to the keyboard is noted at the next sync.
    again.focus();
    noteKeyboard(g, f.doc);
    press(f.svg);
    assert.equal(g.keyboard?.key, 'lead', 'still noted while its handle stands');
});
