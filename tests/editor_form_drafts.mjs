// Inspector forms keep the user's draft across renders (apps/editor/src/form_draft.ts).
import assert from 'node:assert/strict';
import { buildSync } from '../apps/editor/node_modules/esbuild/lib/main.js';
const built = buildSync({
    stdin: {
        contents: "export * from './form_draft'; export { keepOptions } from './ui/kit/steady';",
        resolveDir: 'apps/editor/src',
    },
    bundle: true,
    platform: 'node',
    format: 'esm',
    write: false,
    // The app's stylesheets are the browser's; a module test bundles none.
    loader: { '.css': 'empty' },
});
const drafts = await import(
    'data:text/javascript;base64,' + Buffer.from(built.outputFiles[0].contents).toString('base64')
);
const {
    keepsDraft,
    writeField,
    writeChecked,
    hasDraft,
    clearDrafts,
    carryDrafts,
    writeRebuilt,
    keepOptions,
} = drafts;
globalThis.document = { activeElement: null };
const field = (value = '') => ({
    value,
    selectionStart: null,
    selectionEnd: null,
    focus() {
        document.activeElement = this;
    },
    setSelectionRange(start, end) {
        this.selectionStart = start;
        this.selectionEnd = end;
    },
});

// The decision alone.
assert.equal(keepsDraft(undefined, 'a', '1', '2', false), false, 'nothing written yet');
assert.equal(keepsDraft({ owner: 'a', value: '1' }, 'a', '1', '2', false), true, 'edited');
assert.equal(keepsDraft({ owner: 'a', value: '1' }, 'a', '1', '1', true), true, 'typing');
assert.equal(keepsDraft({ owner: 'a', value: '1' }, 'a', '1', '1', false), false, 'untouched');
assert.equal(keepsDraft({ owner: 'a', value: '1' }, 'b', '1', '2', false), false, 'other owner');
assert.equal(keepsDraft({ owner: 'a', value: '1' }, 'a', '3', '2', true), false, 'new value');

// A typed value survives a render of the same object and value; focus away and it still does.
const x = field();
assert.equal(writeField(x, 'frame-a', '1'), true);
x.focus();
x.value = '1.5';
assert.equal(writeField(x, 'frame-a', '1'), false);
assert.equal(x.value, '1.5');
document.activeElement = null;
assert.equal(writeField(x, 'frame-a', '1'), false, 'edited but unfocused');
assert.equal(x.value, '1.5');
assert.equal(hasDraft(x), true);
// The value changed underneath (an Apply took, an Undo): replaced.
assert.equal(writeField(x, 'frame-a', '2'), true);
assert.equal(x.value, '2');
assert.equal(hasDraft(x), false);
// Another object: replaced.
x.value = '9';
assert.equal(writeField(x, 'frame-b', '2'), true);
assert.equal(x.value, '2');
// Apply clears the draft: the next render writes.
x.value = '7';
clearDrafts([x]);
assert.equal(writeField(x, 'frame-b', '2'), true);
assert.equal(x.value, '2');
// Focus alone keeps an untouched field too, so the caret is not disturbed.
x.focus();
assert.equal(writeField(x, 'frame-b', '2'), false);
document.activeElement = null;

// A checkbox keeps a choice not yet applied.
const box = { type: 'checkbox', checked: false, value: 'on' };
writeChecked(box, 'g', false);
box.checked = true;
assert.equal(writeChecked(box, 'g', false), false);
assert.equal(box.checked, true);
assert.equal(writeChecked(box, 'h', false), true);
assert.equal(box.checked, false);

// Rebuilt rows carry their drafts, focus and selection by key.
const old = field();
writeRebuilt(old, 'tide', 'tide', '2pt', new Map());
old.focus();
old.value = '3pt';
old.setSelectionRange(1, 2);
const unchanged = field();
writeRebuilt(unchanged, 'moon', 'moon', 'a', new Map());
const carried = carryDrafts([
    ['tide', old],
    ['moon', unchanged],
]);
assert.equal(carried.size, 1);
const again = field();
const restore = writeRebuilt(again, 'tide', 'tide', '2pt', carried);
assert.equal(again.value, '3pt');
assert.ok(restore);
restore();
assert.equal(document.activeElement, again);
assert.deepEqual([again.selectionStart, again.selectionEnd], [1, 2]);
// The definition changed underneath: the new one is shown.
const changed = field();
assert.equal(writeRebuilt(changed, 'tide', 'tide', '4pt', carried), null);
assert.equal(changed.value, '4pt');
// A select whose options each render rebuilds (the frame's Shape, a shape's or image's Page): the
// rebuild resets it to its first option, which writeField would keep as a draft; keepOptions keeps
// what it showed, so the render's value stands and a real choice is still a draft.
{
    const select = {
        value: '',
        options: [],
        replaceChildren(...options) {
            this.options = options;
            this.value = options[0]?.value ?? '';
        },
    };
    document.createElement = () => ({});
    const options = (...values) => values.map((value) => [value, value]);
    keepOptions(select, options('rectangle', 'ellipse'));
    assert.equal(writeField(select, 'pond', 'ellipse'), true);
    keepOptions(select, options('rectangle', 'ellipse', 'slip'));
    assert.equal(select.value, 'ellipse');
    assert.equal(writeField(select, 'pond', 'ellipse'), true);
    // Without it, the reset reads as the user's choice and the render's value is lost.
    select.replaceChildren({ value: 'rectangle' }, { value: 'ellipse' });
    assert.equal(writeField(select, 'pond', 'ellipse'), false);
    assert.equal(select.value, 'rectangle');
    // A value no longer offered is not kept.
    select.value = 'slip';
    keepOptions(select, options('rectangle', 'ellipse'));
    assert.equal(select.value, 'rectangle');
    const before = select.options;
    keepOptions(select, options('rectangle', 'ellipse'), 'ellipse');
    assert.equal(select.value, 'ellipse');
    assert.equal(select.options, before);
}
console.log(
    'PASS form drafts: kept across renders of the same object and value, replaced otherwise',
);
