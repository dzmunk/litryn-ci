// Where the page's caret stands, for journeys that compare it before and after a step. Every place is
// from the corner of the first page: the document round the pages may change with nothing moved on the
// screen, as when the rulers come and take their room at its edge (ui/canvas/rulers.ts), so a place in
// that document does not say where a caret stands.
import assert from 'node:assert/strict';
import { jsHook } from './editor_hooks.mjs';

const frame = `document.querySelector(${jsHook('preview.frame')})`;

// An expression, a function of the page frame's window: the first page's corner in its document.
export const pageCorner = `((w)=>{const r=w.document.querySelector('svg.page').getBoundingClientRect();return{x:r.left+w.scrollX,y:r.top+w.scrollY}})`;

// An expression, a function of the page frame's window: the page's `selection`; the `place` of its
// focus in the text (the same in any publication of it, where a stop's number is not: pages made
// exact since number the stops apart); the engine's caret `line`, its top end and its height; and the
// caret `drawn` over the page. What the page does not have is null.
export const pageCaret = `((w)=>{
    const { nativeSelection: s, places } = w.litrynPreview.selectionState();
    const corner = ${pageCorner}(w), near = (n) => Math.round(n * 4) / 4;
    const at = (x, y) => ({ x: near(x - corner.x), y: near(y - corner.y) });
    const c = w.document.querySelector('[data-native-edit=caret]'), m = c?.getScreenCTM();
    const [top, foot] = m
        ? [[c.x1, c.y1], [c.x2, c.y2]]
              .map(([x, y]) => new w.DOMPoint(x.baseVal.value, y.baseVal.value).matrixTransform(m))
              .sort((a, b) => a.y - b.y)
        : [];
    const drawn = w.litrynCaret.state(), focus = places?.[1];
    return {
        selection: s ? { collapsed: s.collapsed, anchor: s.anchor, focus: s.focus } : null,
        place: focus ? [focus.target, focus.page, focus.logical, focus.after].join(':') : null,
        line: top ? { ...at(top.x + w.scrollX, top.y + w.scrollY), h: foot.y - top.y } : null,
        drawn: drawn ? at(drawn.x, drawn.y) : null,
    };
})`;

/** Whether two places are one, to less than a glyph. */
export const samePlace = (a, c) =>
    !!a && !!c && Math.abs(a.x - c.x) <= 0.75 && Math.abs(a.y - c.y) <= 0.75;

/** The caret as the arrow keys move it: `read` as it stands now, its line's top end `x`, `y` and
 * height `h` with it; `caret` once it is drawn where it stands; `key` presses one that moves it and
 * reads it there. `stage` names the journey's step in what fails. */
export function caretMoves(b, stage) {
    const read = async () => {
        const { selection, line, ...rest } = await b.evaluate(
            `${pageCaret}(${frame}.contentWindow)`,
        );
        return { collapsed: selection?.collapsed ?? null, ...line, ...rest };
    };
    const caret = async (what) => {
        let c = null;
        try {
            await b.wait(async () => {
                c = await read();
                return samePlace(c.drawn, c);
            });
        } catch {
            assert.fail(
                `${stage()}: ${what}: the caret is drawn where it stands: ${JSON.stringify(c)}`,
            );
        }
        return c;
    };
    const key = async (name, modifiers = []) => {
        const before = await read();
        await b.key(name, modifiers);
        await b.wait(async () => (await read()).place !== before.place);
        return caret([...modifiers, name].join('+'));
    };
    return { read, caret, key };
}
