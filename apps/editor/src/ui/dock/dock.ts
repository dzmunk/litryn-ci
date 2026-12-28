// The right column's tab group: Properties, Styles and Swatches. Properties holds the selection's
// fields; Styles the styles a person applies; Swatches the document's colours, the ones a paint
// field offers. Window › Styles shows the Styles tab and gives its list the keyboard; Window ›
// Properties shows the Properties tab.
import './dock.css';
import { make } from '../kit/dom';
import { menuButton } from '../kit/menu';
import { tabs } from '../kit/tabs';
import { tooltip } from '../kit/tooltip';
import { swatchesOf } from '../properties/swatches';
import type { UiContext } from '../shell/context';
import { createStylesList } from './styles_list';

interface Dock {
    readonly root: HTMLElement;
    destroy(): void;
}

/** The swatches, each its chip and name; rebuilt only when the document's colours change. */
function swatchList(ui: UiContext) {
    const list = make('ul', 'dock__swatches');
    list.dataset.test = 'swatches.list';
    let shown = '';
    const show = () => {
        const swatches = swatchesOf(ui.store.get());
        const key = JSON.stringify(swatches);
        if (key === shown) return;
        shown = key;
        list.replaceChildren(
            ...swatches.map((swatch) => {
                const row = make('li', 'dock__swatch');
                const chip = make('span', 'dock__chip');
                chip.style.background = swatch.colour;
                tooltip(row, swatch.colour);
                row.append(chip, make('span', '', swatch.name));
                return row;
            }),
        );
    };
    return { list, show };
}

/** The column's menu, at the tabs' end: Advanced Publication shows the story list (each story's
 * composer, a refused one's included), Show all pages and Refresh declarations. */
function columnMenu(ui: UiContext, showProperties: () => void) {
    const menu = menuButton({
        label: 'Properties menu',
        icon: 'panelMenu',
        iconOnly: true,
        variant: 'quiet',
        test: 'dock.menu',
        items: [
            {
                label: 'Advanced Publication',
                test: 'dock.advanced',
                onSelect: () => {
                    showProperties();
                    ui.events.emit('show-advanced');
                },
            },
        ],
    });
    menu.classList.add('dock__menu');
    return menu;
}

export function createDock(ui: UiContext, properties?: HTMLElement): Dock {
    const styles = createStylesList(ui);
    const swatches = swatchList(ui);
    const strip = tabs({
        label: 'Properties, styles and swatches',
        test: 'dock.tabs',
        tabs: [
            ...(properties
                ? [{ value: 'properties', label: 'Properties', test: 'dock.properties' }]
                : []),
            { value: 'styles', label: 'Styles', test: 'dock.styles' },
            { value: 'swatches', label: 'Swatches', test: 'dock.swatches' },
        ],
        onChange: (tab) => {
            if (tab === 'swatches') swatches.show();
        },
    });
    strip.classList.add('dock__tabs');
    for (const name of ['styles', 'swatches', ...(properties ? ['properties'] : [])])
        strip.panel(name).classList.add('dock__panel');
    if (properties) strip.panel('properties').append(properties);
    styles.list.classList.add('dock__list');
    strip.panel('styles').append(styles.create, styles.list, styles.error);
    strip.panel('swatches').append(swatches.list);
    const root = make('section', 'dock');
    root.dataset.test = 'dock.panel';
    root.setAttribute('aria-label', 'Properties, styles and swatches');
    root.append(strip, ...(properties ? [columnMenu(ui, () => (strip.value = 'properties'))] : []));
    const count = () => strip.setCount('styles', styles.count() || null);
    const unwatch = [
        ui.store.watch((s) => s.model.publishing?.graph.styles.length ?? 0, count),
        ui.store.watch(
            (s) => s.model.publishing?.graph,
            () => {
                if (strip.value === 'swatches') swatches.show();
            },
        ),
        // Window › Properties shows the column on its Properties tab.
        ui.events.on('toggle-panel', (name) => {
            if (name === 'properties' && properties) strip.value = 'properties';
        }),
        ui.events.on('show-dock', (tab) => {
            // The tabs stand in the Properties column: a hidden column shows first.
            if (root.closest('[hidden]')) ui.events.emit('toggle-panel', 'properties');
            strip.value = tab;
            if (tab === 'styles') styles.list.focus();
        }),
    ];
    count();
    return {
        root,
        destroy: () => {
            styles.destroy();
            unwatch.forEach((stop) => stop());
        },
    };
}
