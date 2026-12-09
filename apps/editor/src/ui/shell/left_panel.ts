// The left panel: Pages, Layers and Outline, one tab each. The tab is the workspace's, kept per
// browser (Write opens Outline). Window › Pages, Layers and Outline show the panel on their tab,
// and close it when it already shows that tab; its × closes it.
import { tabs } from '../kit/tabs';
import type { LeftTab } from '../../state/slices';
import { type UiContext, runCommand } from './context';

/** Shows `aside`'s Pages, Layers and Outline in tabs after `close`, its close button. */
export function createLeftPanel(
    ui: UiContext,
    aside: HTMLElement,
    close: HTMLElement,
    parts: Record<LeftTab, HTMLElement>,
) {
    const strip = tabs({
        label: 'Left panel',
        test: 'left.tabs',
        tabs: [
            { value: 'pages', label: 'Pages', test: 'left.pages' },
            { value: 'layers', label: 'Layers', test: 'left.layers' },
            { value: 'outline', label: 'Outline', test: 'left.outline' },
        ],
        value: ui.store.get().workspace.leftTab,
        onChange: (tab) => runCommand(ui, 'left-panel.tab', tab),
    });
    strip.classList.add('left-panel__tabs');
    for (const tab of ['pages', 'layers', 'outline'] as const) strip.panel(tab).append(parts[tab]);
    // In a narrow window the panel is a drawer, shown while `data-open` says so.
    const showing = () => !aside.hidden && aside.getClientRects().length > 0;
    function hide() {
        aside.hidden = true;
        aside.dataset.open = 'false';
    }
    // At once, so a control of the tab can take the focus now.
    function show(tab: LeftTab) {
        aside.hidden = false;
        aside.dataset.open = 'true';
        strip.value = tab;
        runCommand(ui, 'left-panel.tab', tab);
    }
    const unwatch = [
        ui.store.watch(
            (s) => s.workspace.leftTab,
            (tab) => (strip.value = tab),
        ),
        ui.events.on('toggle-panel', (name) => {
            if (name === 'properties') return;
            if (showing() && strip.value === name) hide();
            else show(name);
        }),
        ui.events.on('show-panel', show),
    ];
    close.addEventListener('click', hide);
    close.after(strip);
    return { destroy: () => unwatch.forEach((stop) => stop()) };
}
