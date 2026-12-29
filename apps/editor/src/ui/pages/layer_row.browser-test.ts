import { assert, test } from '../../testing/browser_harness';
import { whyAt } from '../kit/barred';
import { eyeButton, layerRowMenu, lockButton } from './layer_row';

test("a Layers row's Hide and Lock are named icons pressed while they hold", () => {
    let toggled = 0;
    const eye = eyeButton(false, 'note-frame', () => ++toggled);
    const hidden = eyeButton(true, 'note-frame', () => ++toggled);
    const lock = lockButton(true, 'layer art', () => ++toggled, 'On every page');
    assert.equal(eye.getAttribute('aria-label'), 'Hide note-frame', 'Hide');
    assert.equal(eye.getAttribute('aria-pressed'), 'false', 'not pressed');
    assert.equal(hidden.getAttribute('aria-label'), 'Show note-frame', 'Show while hidden');
    assert.equal(hidden.getAttribute('aria-pressed'), 'true', 'pressed while hidden');
    assert.equal(lock.getAttribute('aria-label'), 'Unlock layer art', 'Unlock while locked');
    assert.equal(lock.dataset.test, 'layers.lock', 'its hook');
    assert.ok(!!eye.querySelector('svg') && !eye.textContent, 'an icon, no text');
    eye.click();
    lock.click();
    assert.equal(toggled, 2, 'each toggles');
});

test("a Layers row's context menu acts on its row", () => {
    const pick = document.createElement('button');
    pick.textContent = 'note-frame';
    document.body.append(pick);
    const done: string[] = [];
    layerRowMenu(pick, 'no id', (verb) => done.push(verb));
    try {
        pick.focus();
        pick.dispatchEvent(
            new KeyboardEvent('keydown', { key: 'F10', shiftKey: true, bubbles: true }),
        );
        const menu = document.body.lastElementChild as HTMLElement;
        assert.equal(menu.dataset.test, 'layers.menu', 'Shift+F10 opens it');
        const labels = [...menu.querySelectorAll('[role=menuitem]')].map((e) => e.textContent);
        assert.equal(
            labels.join('|'),
            'Show in Source|Bring to Front|Send to Back|Rename…|Move By…|Move Into Group…',
            'its verbs',
        );
        const rename = menu.querySelector<HTMLButtonElement>('[data-test="layers.menu-rename"]')!;
        assert.ok(rename.disabled, 'no Rename without an id');
        assert.equal(whyAt(rename), 'no id', 'which it says');
        menu.querySelector<HTMLElement>('[data-test="layers.menu-back"]')!.click();
        assert.equal(done.join(), 'back', 'the verb, on its row');
    } finally {
        pick.remove();
    }
});
