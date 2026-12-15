// The dock under Properties (the workspace design's Dock): the libraries a person applies from,
// one tab each. Styles is its first tab; Window › Styles shows it and gives it the keyboard.
import './dock.css';
import { make } from '../kit/dom';
import { tabs } from '../kit/tabs';
import type { UiContext } from '../shell/context';
import { createStylesList } from './styles_list';

interface Dock {
    readonly root: HTMLElement;
    destroy(): void;
}

export function createDock(ui: UiContext): Dock {
    const styles = createStylesList(ui);
    const strip = tabs({
        label: 'Dock',
        test: 'dock.tabs',
        tabs: [{ value: 'styles', label: 'Styles', test: 'dock.styles' }],
        value: 'styles',
    });
    strip.classList.add('dock__tabs');
    strip.panel('styles').classList.add('dock__panel');
    styles.list.classList.add('dock__list');
    strip.panel('styles').append(styles.list, styles.error);
    const root = make('section', 'dock');
    root.dataset.test = 'dock.panel';
    root.setAttribute('aria-label', 'Dock');
    root.append(strip);
    const count = () => strip.setCount('styles', styles.count() || null);
    const unwatch = [
        ui.store.watch((s) => s.model.publishing?.graph.styles.length ?? 0, count),
        ui.events.on('show-dock', () => {
            // The dock stands in Properties: a hidden panel shows first.
            if (root.closest('[hidden]')) ui.events.emit('toggle-panel', 'properties');
            styles.list.focus();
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
