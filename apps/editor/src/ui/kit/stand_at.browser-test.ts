import { assert, test } from '../../testing/browser_harness';
import { colourWell } from './colour_well';
import { dropdown } from './dropdown';
import { menuButton } from './menu';
import { menuBar } from './menu_bar';

const names = Array.from({ length: 120 }, (_, i) => `The item numbered ${i}`);
const items = () => names.map((label) => ({ label }));
// Eight stand in a row.
const swatches = () =>
    names.flatMap((name) => [...'abcdefgh'].map((c) => ({ name: name + c, colour: '#123456' })));
/** Each kind of control that opens something against itself, here longer than the window. */
const kinds: Record<string, () => HTMLElement> = {
    'a menu bar': () => menuBar({ label: 'Main', menus: [{ label: 'File', items }] }),
    'a menu button': () => menuButton({ label: 'More', items: items() }),
    'a dropdown': () =>
        dropdown({
            label: 'Style',
            choices: () => names.map((label) => ({ value: label, label })),
        }),
    'a colour well': () => colourWell({ label: 'Fill', kind: 'fill', swatches: swatches() }),
};

test('what a control opens stands inside the window, at each corner of it', (root) => {
    for (const [kind, make] of Object.entries(kinds))
        for (const corner of [
            'left:0;top:0',
            'right:0;top:0',
            'left:0;bottom:0',
            'right:0;bottom:0',
        ]) {
            const name = `${kind} at ${corner}`;
            const holder = document.createElement('div');
            holder.style.cssText = `position:fixed;${corner}`;
            const control = make();
            holder.append(control);
            root.append(holder);
            control.querySelector('button')!.click();
            const box = control.querySelector(
                '[role=menu]:not([hidden]),[role=dialog]:not([hidden])',
            )!;
            const { left, top, right, bottom } = box.getBoundingClientRect();
            assert.ok(
                left >= 0 && right <= innerWidth,
                `${name}: ${left} to ${right} of ${innerWidth}`,
            );
            assert.ok(
                top >= 0 && bottom <= innerHeight,
                `${name}: ${top} to ${bottom} of ${innerHeight}`,
            );
            assert.ok(box.scrollHeight > box.clientHeight, `${name}: the rest is scrolled to`);
            assert.equal(document.scrollingElement!.scrollLeft, 0, `${name}: the page stays`);
            holder.remove();
        }
});
