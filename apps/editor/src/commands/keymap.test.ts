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
const run = (event: KeyEventLike, context: 'text' | 'field' | 'object' = 'text') =>
    resolveKey(bindings, event, context);

test('the ruled map: Word and Docs keys for undo, redo, link and export', () => {
    assert.equal(run(press('z', 'KeyZ', ['Ctrl'])), 'edit.undo');
    assert.equal(run(press('y', 'KeyY', ['Ctrl'])), 'edit.redo');
    assert.equal(run(press('Z', 'KeyZ', ['Ctrl', 'Shift'])), 'edit.redo');
    assert.equal(run(press('k', 'KeyK', ['Ctrl'])), 'insert.link');
    assert.equal(run(press('p', 'KeyP', ['Ctrl'])), 'file.export');
    assert.equal(run(press('h', 'KeyH', ['Ctrl'])), 'edit.replace');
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

test('punctuation matches the printed character', () => {
    assert.equal(run(press('.', 'Period', ['Ctrl'])), 'format.superscript');
    assert.equal(run(press(',', 'Comma', ['Ctrl'])), 'format.subscript');
    assert.equal(run(press('>', 'Period', ['Ctrl', 'Shift'])), null);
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

test('the source pane and the canvas zoom take the backquote key and the browsers’ zoom keys', () => {
    assert.equal(run(press('`', 'Backquote', ['Ctrl'])), 'view.source-pane');
    assert.equal(run(press('ö', 'Backquote', ['Ctrl'])), 'view.source-pane', 'by the physical key');
    assert.equal(run(press('`', 'Backquote', ['Meta'])), null, '⌘` stays the system’s');
    assert.equal(run(press('=', 'Equal', ['Ctrl'])), 'view.zoom-in');
    assert.equal(run(press('-', 'Minus', ['Ctrl'])), 'view.zoom-out');
    assert.equal(run(press('0', 'Digit0', ['Ctrl'])), 'view.fit-page');
});
