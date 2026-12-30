// Test hooks: how journeys find the editor's controls.
//
// Every control, field, panel, dialog, menu, menu item and list row a journey touches carries a
// `data-test` attribute naming what it does, never where it sits: `format.strong`,
// `style.apply-story`, `export.pdf-proof`, `layers.visibility`. The name is `area.action` in lower
// case with hyphens; the area is a function of the document (format, insert, frame, graphic,
// image, layers, export, ...), not a panel, so a control keeps its hook when the workspace moves
// or restyles it. Ids, classes and data-command values belong to the app's own code and may
// change; a journey never selects a control by them, by its text or by its DOM position.
//
// A repeated item (a layer row, a page, an example) has one hook for its kind and is told apart
// by its key: a semantic data attribute the app already writes (`data-layer`, `data-page`,
// `data-publishing-object`, `data-setting`, `data-recovery-id`, ...) or, where it has none,
// `data-test-key` (`hookKey`). Keys are data, not position.
//
// Allowed without a hook, because they are not editor controls: CodeMirror's own DOM (`.cm-*`),
// the rendered document inside the preview frame (`svg.page`, `data-native-edit`, `data-image`,
// `data-graphic`, ...: native output, not chrome), elements a journey creates itself, and colours
// in source text. A journey may still read a control's visible text where the text is what it
// checks (a notice, a label, an example's name); it never finds the control by that text.
//
// tests/editor_test_hooks.mjs checks that every hook a journey names exists in the built app and
// that no journey selects a control by a raw id, class or command attribute.
const NAME = /^[a-z][a-z0-9-]*(\.[a-z0-9][a-z0-9-]*)+$/;
const named = (name) => {
    if (!NAME.test(name)) throw Error(`Not a test hook name: ${name}`);
    return name;
};
// The CSS selector of a hooked element, for driver calls (`click`, `reveal`, ...) and for
// composing selectors.
export const hook = (name) => `[data-test="${named(name)}"]`;
// A field's control (its input, textarea, select, dropdown or radio group) by the field's hook.
export const fieldControl = (name) =>
    `${hook(name)} :is(input, textarea, select, .kit-dropdown__trigger, [role=radiogroup])`;
// One keyed item of a repeated hook.
export const hookKey = (name, key) => `${hook(name)}[data-test-key=${JSON.stringify(String(key))}]`;
// The same selector, with `rest` appended, as a JavaScript string literal to splice into page
// code: document.querySelector(${jsHook('status.notice')}).
export const jsHook = (name, rest = '') => JSON.stringify(hook(name) + rest);
// A field's control as a JavaScript string literal.
export const jsFieldControl = (name) => JSON.stringify(fieldControl(name));
// A keyed item's selector as a JavaScript string literal.
export const jsHookKey = (name, key, rest = '') => JSON.stringify(hookKey(name, key) + rest);

// Why a control, given as page code, cannot be used now; '' where it can.
export const jsWhy = (control) => `(${control}?.closest('[data-why]')?.dataset.why??'')`;

// The full visible refusal. At narrow widths the status bar's mark opens the whole message.
export const jsRefusal = `((n)=>!n.hidden&&n.dataset.kind==='refusal'?n.dataset.tooltip:'')(document.querySelector(${jsHook('status.notice')}))`;
