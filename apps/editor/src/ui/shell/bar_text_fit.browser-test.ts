// No text of the menu bar or its menus, the action bar with the text toolbar, or the dock is cut
// short in a window 1280, 1440 or 1920 pixels wide (EDITOR_APP "Size, naming and styles"), as
// shell_text_fit.browser-test.ts proves of the status bar, the Pages panel and Properties' head.
import { createRegistry, type CommandContext } from '../../commands/registry';
import { commandSpecs } from '../../commands/specs';
import { createEvents } from '../../state/events';
import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { assert, test } from '../../testing/browser_harness';
import { cutTexts, faces, painted, settle, tokenAt, WIDTHS } from '../../testing/text_fit';
import { createDock } from '../dock/dock';
import { make } from '../kit/dom';
import '../properties/publishing.css';
import { createActionBar } from './action_bar';
import type { UiContext } from './context';
import { createMenuBar } from './menu_bar';

/** The shell's bars over the real command registry, with nothing behind its commands. */
function shell() {
    const { store, writers } = createStore(initialState());
    const events = createEvents();
    const commands = createRegistry(commandSpecs, {} as CommandContext, store, writers.feedback);
    const ui: UiContext = { store, events, commands };
    return { ui, writers };
}

test('the menu bar, its menus and theirs, and the action bar show their words whole at each width', async (root) => {
    await faces();
    const { ui } = shell();
    const menuBar = createMenuBar(ui),
        actionBar = createActionBar(ui);
    root.append(menuBar.root, actionBar.root);
    const triggers = [
        ...menuBar.root.querySelectorAll<HTMLButtonElement>('.kit-menu-bar__trigger'),
    ];
    assert.ok(triggers.length > 4, `the menus, ${triggers.length}`);
    /** The menu `item` opens, its words whole, and those its own items open. */
    const whole = (item: HTMLButtonElement, width: number) => {
        const name = `${item.textContent} at ${width}`;
        // Its words are measured where nothing is chosen that it could act on.
        item.disabled = false;
        item.click();
        const menu = root.querySelector(`#${item.getAttribute('aria-controls')}`)!;
        assert.ok(menu.checkVisibility(), `${name}: it opens`);
        assert.equal(cutTexts(menu).join('; '), '', `${name}: nothing cut`);
        for (const inner of menu.querySelectorAll<HTMLButtonElement>('[aria-haspopup]'))
            if (inner.closest('[role=menu]') === menu) whole(inner, width);
    };
    try {
        for (const width of WIDTHS) {
            root.style.width = `${width}px`;
            await painted();
            assert.equal(cutTexts(root).join('; '), '', `at ${width}: nothing cut`);
            for (const trigger of triggers) whole(trigger, width);
            // A press elsewhere closes the last one opened.
            document.body.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true }));
        }
    } finally {
        menuBar.destroy();
        actionBar.destroy();
    }
});

test('the dock’s tabs and its Styles list show their words whole at each width', async (root) => {
    await faces();
    const { ui, writers } = shell();
    const styles = [
        { id: 'body', base: null, for: null },
        { id: '#2', base: null, for: { command: 'heading', kind: '', level: 0 } },
        { id: 'pull-quote-attribution', base: 0, for: null, nameReferences: 12 },
        { id: 'house.caption-small', base: null, for: null },
    ];
    writers.session.set({ document: '1', revision: '4' });
    writers.model.set({
        publishing: {
            key: { document: '1', revision: '4', publication: 'p' },
            graph: { styles } as never,
        },
    });
    const panel = make('aside');
    panel.id = 'publishing-panel';
    panel.style.height = '600px';
    const dock = createDock(ui);
    panel.append(dock.root);
    root.append(panel);
    try {
        for (const width of WIDTHS) {
            panel.style.setProperty('--col-right', tokenAt('--col-right', width));
            for (const tab of dock.root.querySelectorAll<HTMLElement>('[role=tab]')) {
                tab.click();
                await settle();
                const at = `${tab.textContent} at ${width}`;
                assert.equal(cutTexts(panel).join('; '), '', `${at}: nothing cut`);
            }
        }
    } finally {
        dock.destroy();
    }
});
