import { initialState } from '../../state/slices';
import { createStore } from '../../state/store';
import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from './context';
import { createLeftPanel } from './left_panel';

const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

test('the left panel shows Pages, Layers and Outline in tabs the workspace remembers', async () => {
    const { store, writers } = createStore(initialState());
    const ran: unknown[] = [];
    const commands = {
        run: (id: string, tab: unknown) => {
            ran.push([id, tab]);
            writers.workspace.set({ leftTab: tab as 'pages' });
        },
    };
    const events = createEvents();
    const ui = { store, events, commands } as unknown as UiContext;
    const aside = document.createElement('aside');
    const close = document.createElement('button');
    const [pages, layers, outline] = ['Pages', 'Layers', 'Outline'].map((text) => {
        const part = document.createElement('div');
        part.textContent = text;
        return part;
    });
    aside.append(close);
    document.body.append(aside);
    const panel = createLeftPanel(ui, aside, close, { pages, layers, outline });
    const tab = (value: string) => aside.querySelector<HTMLElement>(`[data-test="left.${value}"]`)!;
    const shown = () => [pages, layers, outline].find((part) => part.closest('[hidden]') === null);
    try {
        assert.equal(shown(), pages, 'Pages first');
        tab('layers').click();
        assert.equal(JSON.stringify(ran), '[["left-panel.tab","layers"]]', 'a workspace choice');
        await settle();
        assert.equal(shown(), layers, 'Layers shows');
        writers.workspace.set({ leftTab: 'outline' });
        await settle();
        assert.equal(shown(), outline, 'Write opens Outline');
        events.emit('toggle-panel', 'outline');
        assert.ok(aside.hidden, 'Window › Outline closes the panel showing Outline');
        events.emit('toggle-panel', 'outline');
        assert.ok(!aside.hidden, 'and shows it again');
        events.emit('show-panel', 'pages');
        assert.equal(shown(), pages, 'a control of the tab can take the focus at once');
        events.emit('toggle-panel', 'properties');
        assert.ok(!aside.hidden, 'Properties is not this panel');
        close.click();
        assert.ok(aside.hidden, '× closes it');
    } finally {
        panel.destroy();
        aside.remove();
    }
});
