import { assert, test } from '../../testing/browser_harness';
import { colourWell } from './colour_well';
import { dropdown } from './dropdown';
import { contextMenu, menuButton } from './menu';
import { menuBar } from './menu_bar';
import { hearIn, standsOpen } from './stands_open';

const items = () => [{ label: 'One' }, { label: 'Two' }];
const opened = (control: HTMLElement) =>
    control.querySelector<HTMLElement>('[role=menu]:not([hidden]),[role=dialog]:not([hidden])');
/** Each kind of control that opens something over the page. */
const kinds: Record<string, () => HTMLElement> = {
    'a menu bar': () => menuBar({ label: 'Main', menus: [{ label: 'File', items }] }),
    'a menu button': () => menuButton({ label: 'More', items: items() }),
    'a dropdown': () => dropdown({ label: 'Style', choices: () => [{ value: 'a', label: 'A' }] }),
    'a colour well': () => colourWell({ label: 'Fill', kind: 'fill', swatches: [] }),
};

/** A page document beside the editor's, heard as the shell hears the page's; what reaches it. */
async function page(root: HTMLElement) {
    const frame = document.createElement('iframe');
    frame.srcdoc = '<p>Text</p>';
    root.append(frame);
    await new Promise((done) => frame.addEventListener('load', done, { once: true }));
    const view = frame.contentWindow!;
    hearIn(view);
    const reached: string[] = [];
    for (const type of ['pointerdown', 'keydown'])
        view.document.addEventListener(type, () => reached.push(type), true);
    const text = view.document.body.firstElementChild!;
    return {
        reached,
        press: () => text.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true })),
        key: (key: string) =>
            text.dispatchEvent(
                new KeyboardEvent('keydown', { key, bubbles: true, cancelable: true }),
            ),
    };
}

test('a press on the page, or Escape there, closes what stands open over it', async (root) => {
    const { reached, press, key } = await page(root);
    for (const [kind, make] of Object.entries(kinds)) {
        const control = make();
        root.append(control);
        const open = () => {
            control.querySelector('button')!.click();
            assert.ok(opened(control), `${kind} opens`);
        };
        open();
        press();
        assert.ok(!opened(control), `a press on the page closes ${kind}`);
        open();
        key('a');
        assert.ok(opened(control), `a letter typed on the page leaves ${kind} open`);
        reached.length = 0;
        assert.ok(!key('Escape'), 'Escape is taken');
        assert.ok(!opened(control), `Escape on the page closes ${kind}`);
        assert.equal(reached.join(), '', 'and does nothing more there');
        control.remove();
    }
    key('Escape');
    press();
    assert.equal(reached.join(), 'keydown,pointerdown', 'with nothing open the page has both');
});

test("a right click's menu closes with a press on the page and with Escape there", async (root) => {
    const { press, key } = await page(root);
    const target = document.createElement('span');
    root.append(target);
    const menu = contextMenu(target, 'Text', items);
    const open = () => document.body.querySelector('.kit-menu--context');
    for (const close of [press, () => key('Escape')]) {
        menu.open(10, 10);
        assert.ok(open(), 'open');
        close();
        assert.ok(!open(), 'closed');
    }
});

test('Escape closes what opened last alone, a press all but what it falls on', (root) => {
    const parts = ['outer', 'inner'].map(() => {
        const from = document.createElement('button');
        const box = document.createElement('div');
        root.append(from, box);
        const held = standsOpen(box, from, () => {
            held.abort();
            box.hidden = true;
        });
        return { from, box };
    });
    const shut = () => parts.map(({ box }) => box.hidden).join();
    const press = (at: Element) =>
        at.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
    document.body.dispatchEvent(
        new KeyboardEvent('keydown', { key: 'Escape', bubbles: true, cancelable: true }),
    );
    assert.equal(shut(), 'false,true', 'Escape');
    press(parts[0]!.box);
    press(parts[0]!.from);
    assert.equal(shut(), 'false,true', 'a press inside, or on what opened it, is its own');
    press(document.body);
    assert.equal(shut(), 'true,true', 'a press elsewhere');
});

test('what was taken away with its list open takes no Escape', async (root) => {
    const { reached, key } = await page(root);
    const control = kinds['a dropdown']!();
    root.append(control);
    control.querySelector('button')!.click();
    assert.ok(opened(control), 'open');
    control.remove();
    key('Escape');
    assert.equal(reached.join(), 'keydown', 'the page has it');
});
