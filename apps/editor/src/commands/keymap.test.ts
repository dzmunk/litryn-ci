import { test } from 'node:test';
import assert from 'node:assert/strict';
import { parseChord, resolveKey, typesAltGrCharacter, type KeyEventLike } from './keymap';
import { commandSpecs } from './specs';

const press = (key: string, code: string, mods: string[] = [], extra = {}): KeyEventLike => ({
    key,
    code,
    ctrlKey: mods.includes('Ctrl'),
    metaKey: mods.includes('Meta'),
    altKey: mods.includes('Alt'),
    shiftKey: mods.includes('Shift'),
    ...extra,
});
const bindings = commandSpecs.flatMap((s) =>
    (s.keys ?? []).map((keys) => ({ id: s.id, keys, scope: s.scope })),
);
const run = (event: KeyEventLike, context: 'page' | 'text' | 'field' | 'object' = 'text') =>
    resolveKey(bindings, event, context);

test('the ruled map: Word and Docs keys for undo, redo, link and export', () => {
    assert.equal(run(press('z', 'KeyZ', ['Ctrl'])), 'edit.undo');
    assert.equal(run(press('y', 'KeyY', ['Ctrl'])), 'edit.redo');
    assert.equal(run(press('Z', 'KeyZ', ['Ctrl', 'Shift'])), 'edit.redo');
    assert.equal(run(press('k', 'KeyK', ['Ctrl'])), 'insert.link');
    assert.equal(run(press('p', 'KeyP', ['Ctrl'])), 'file.export');
    assert.equal(run(press('h', 'KeyH', ['Ctrl'])), 'edit.replace');
});

test("Tab is the page's (next cell, list level, tab) and Source keeps its own", () => {
    assert.equal(run(press('Tab', 'Tab'), 'page'), 'text.tab');
    assert.equal(run(press('Tab', 'Tab', ['Shift']), 'page'), 'text.shift-tab');
    assert.equal(run(press('Tab', 'Tab'), 'text'), null);
    assert.equal(run(press('Tab', 'Tab'), 'field'), null);
    assert.equal(run(press('b', 'KeyB', ['Ctrl']), 'page'), 'format.strong');
    assert.equal(run(press('N', 'KeyN', ['Ctrl', 'Shift']), 'page'), 'paragraph.body-text');
});

test('an arrow is written by its direction, and every binding names a key browsers send', () => {
    assert.equal(run(press('ArrowRight', 'ArrowRight', ['Alt', 'Shift'])), 'list.increase-level');
    assert.equal(run(press('ArrowLeft', 'ArrowLeft', ['Alt', 'Shift'])), 'list.decrease-level');
    assert.equal(run(press('ArrowRight', 'ArrowRight', ['Shift'])), null);
    for (const { keys } of bindings) assert.equal(!!parseChord(keys).key, true, keys);
    for (const no of ['Ctrl+', 'Ctrl+Rigth', 'Strg+K']) assert.throws(() => parseChord(no));
});

test('⌘ stands for Ctrl, except ⌘Y, which stays the browser’s', () => {
    assert.equal(run(press('z', 'KeyZ', ['Meta'])), 'edit.undo');
    assert.equal(run(press('b', 'KeyB', ['Meta'])), 'format.strong');
    assert.equal(run(press('y', 'KeyY', ['Meta'])), null);
});

test('digits match the key, not the character Shift makes', () => {
    assert.equal(run(press('%', 'Digit5', ['Alt', 'Shift'])), 'format.strike');
    assert.equal(run(press('X', 'KeyX', ['Ctrl', 'Shift'])), 'format.strike');
    assert.equal(run(press('u', 'KeyU', ['Ctrl'])), 'format.underline');
    assert.equal(run(press('1', 'Digit1', ['Ctrl', 'Alt'])), 'insert.heading-1');
    assert.equal(run(press('&', 'Digit1', ['Ctrl', 'Alt'])), null, 'AltGr character on the key');
});

test('Equal and shifted Equal take text up or down in text, and zoom in where no caret is', () => {
    assert.equal(run(press('=', 'Equal', ['Ctrl'])), 'format.subscript');
    assert.equal(run(press('+', 'Equal', ['Ctrl', 'Shift'])), 'format.superscript');
    assert.equal(run(press('=', 'Equal', ['Ctrl', 'Shift'])), 'format.superscript');
    assert.equal(run(press('=', 'Digit0', ['Ctrl', 'Shift'])), 'format.subscript');
    assert.equal(run(press('+', 'Equal', ['Ctrl', 'Shift']), 'page'), 'format.superscript');
    assert.equal(run(press('=', 'Equal', ['Ctrl']), 'field'), 'view.zoom-in');
    assert.equal(run(press('+', 'Equal', ['Ctrl', 'Shift']), 'object'), 'view.zoom-in');
    // With no caret the scripts cannot act: the key zooms, in Source's context or the page's.
    const noCaret = (id: string) => id !== 'format.subscript' && id !== 'format.superscript';
    for (const context of ['text', 'page'] as const) {
        const at = (event: KeyEventLike) => resolveKey(bindings, event, context, noCaret);
        assert.equal(at(press('=', 'Equal', ['Ctrl'])), 'view.zoom-in');
        assert.equal(at(press('+', 'Equal', ['Ctrl', 'Shift'])), 'view.zoom-in');
        assert.equal(at(press('=', 'Digit0', ['Ctrl', 'Shift'])), 'view.zoom-in');
    }
    // Nothing that can act: the nearest says why.
    assert.equal(
        resolveKey(bindings, press('=', 'Equal', ['Ctrl']), 'text', () => false),
        'format.subscript',
    );
});

test('Ctrl++ and Ctrl+- zoom from anywhere: the keypad, and a layout with a + key of its own', () => {
    for (const context of ['text', 'page', 'field', 'object'] as const) {
        assert.equal(run(press('+', 'NumpadAdd', ['Ctrl']), context), 'view.zoom-in');
        assert.equal(run(press('+', 'Minus', ['Ctrl']), context), 'view.zoom-in', 'Danish');
        assert.equal(run(press('+', 'BracketRight', ['Ctrl']), context), 'view.zoom-in', 'German');
        assert.equal(run(press('-', 'Minus', ['Ctrl']), context), 'view.zoom-out');
        assert.equal(run(press('-', 'NumpadSubtract', ['Ctrl']), context), 'view.zoom-out');
        assert.equal(run(press('-', 'Slash', ['Ctrl']), context), 'view.zoom-out', 'Danish');
    }
    assert.equal(run(press('_', 'Minus', ['Ctrl', 'Shift'])), null);
    assert.equal(run(press('+', 'NumpadAdd')), null);
    // German: Shift on that key, printing *, still brings an object to the front.
    assert.equal(run(press('*', 'BracketRight', ['Ctrl', 'Shift']), 'object'), 'object-menu.front');
    assert.equal(parseChord('Ctrl++').key, '+');
    assert.equal(parseChord('Ctrl+Shift++').shift, true);
    assert.equal(parseChord('Ctrl+-').key, '-');
});

test('object commands keep the text and field shortcuts separate', () => {
    for (const [key, code, shift, command] of [
        ['[', 'BracketLeft', false, 'object-menu.backward'],
        [']', 'BracketRight', false, 'object-menu.forward'],
        ['{', 'BracketLeft', true, 'object-menu.back'],
        ['}', 'BracketRight', true, 'object-menu.front'],
        ['G', 'KeyG', true, 'object-menu.ungroup'],
        ['g', 'KeyG', false, 'object-menu.group'],
        ['d', 'KeyD', false, 'object.duplicate'],
    ] as const) {
        const stroke = press(key, code, shift ? ['Ctrl', 'Shift'] : ['Ctrl']);
        assert.equal(run(stroke, 'object'), command);
        assert.equal(run(stroke, 'field'), null);
        assert.notEqual(run(stroke, 'text'), command);
    }
    assert.equal(run(press('[', 'Digit8', ['Ctrl', 'Alt']), 'object'), null);
});

test('alignment takes a shortcut only when editing text', () => {
    for (const [letter, mode] of [
        ['l', 'start'],
        ['e', 'center'],
        ['r', 'end'],
        ['j', 'justify'],
    ] as const) {
        const stroke = press(letter, 'Key' + letter.toUpperCase(), ['Ctrl']);
        assert.equal(run(stroke), 'type.align-' + mode);
        assert.equal(run(stroke, 'field'), null);
        assert.equal(run(stroke, 'object'), null);
    }
});

test('line spacing is a text command on the digit keys', () => {
    for (const [key, mode] of [
        ['1', 'single'],
        ['5', 'one-half'],
        ['2', 'double'],
    ]) {
        const stroke = press(key, 'Digit' + key, ['Ctrl']);
        assert.equal(run(stroke), 'type.' + mode);
        assert.equal(run(stroke, 'field'), null);
        assert.equal(run(stroke, 'object'), null);
    }
});

test('letters on a non-Latin layout fall back to the physical key', () => {
    assert.equal(run(press('и', 'KeyB', ['Ctrl'])), 'format.strong');
    assert.equal(run(press('я', 'KeyZ', ['Ctrl'])), 'edit.undo');
});

test('an AltGr character is typed, never taken', () => {
    const at = press('@', 'KeyQ', ['Ctrl', 'Alt']);
    assert.equal(typesAltGrCharacter(at), true);
    assert.equal(run(press('ð', 'KeyD', ['Ctrl', 'Alt'])), null, 'AltGr+D on a Nordic layout');
    assert.equal(run(press('d', 'KeyD', ['Ctrl', 'Alt'])), 'insert.endnote');
    const altGraph = press('f', 'KeyF', ['Ctrl', 'Alt'], {
        getModifierState: (m: string) => m === 'AltGraph',
    });
    assert.equal(run(altGraph), null);
});

test('nothing is taken during a composition', () => {
    assert.equal(run(press('z', 'KeyZ', ['Ctrl'], { isComposing: true })), null);
    assert.equal(run(press('Process', 'KeyZ', ['Ctrl'], { keyCode: 229 })), null);
});

test('text commands stay out of form fields; application commands do not', () => {
    assert.equal(run(press('b', 'KeyB', ['Ctrl']), 'field'), null);
    assert.equal(run(press('z', 'KeyZ', ['Ctrl']), 'field'), 'edit.undo');
    assert.equal(run(press('b', 'KeyB', ['Ctrl']), 'object'), null);
    assert.equal(run(press('F6', 'F6')), 'view.switch-pane');
});

test('modifiers must match exactly', () => {
    assert.equal(run(press('z', 'KeyZ', ['Ctrl', 'Alt'])), null);
    assert.equal(run(press('b', 'KeyB')), null);
    assert.equal(run(press('s', 'KeyS', ['Ctrl', 'Shift'])), null);
});

test('every binding parses and no two bindings of a scope share a chord', () => {
    const seen = new Set<string>();
    for (const b of bindings) {
        const chord = JSON.stringify([parseChord(b.keys), b.scope]);
        assert.equal(seen.has(chord), false, `${b.keys} is bound twice`);
        seen.add(chord);
    }
    assert.throws(() => parseChord('Hyper+X'));
});

test('the backquote toggles Source and zero fits the page or sets actual size', () => {
    assert.equal(run(press('`', 'Backquote', ['Ctrl'])), 'view.source-pane');
    assert.equal(run(press('ö', 'Backquote', ['Ctrl'])), 'view.source-pane', 'by the physical key');
    assert.equal(run(press('`', 'Backquote', ['Meta'])), null, '⌘` stays the system’s');
    assert.equal(run(press('0', 'Digit0', ['Ctrl', 'Alt'])), 'view.actual-size');
    assert.equal(run(press('}', 'Digit0', ['Ctrl', 'Alt'])), null);
    assert.equal(run(press('0', 'Digit0', ['Ctrl'])), 'view.fit-page');
});
