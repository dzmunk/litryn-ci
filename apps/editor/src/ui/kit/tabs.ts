// Tabs: a tablist whose tabs show one panel each. Arrows, Home and End move between tabs and
// choose them; each tab can carry a count.
import './tabs.css';
import { type Hooked, hooked, make, uid } from './dom';

type TabSpec = Hooked & { value: string; label: string; count?: number };
type KitTabs = HTMLElement & {
    value: string;
    panel(value: string): HTMLElement;
    setCount(value: string, count: number | null): void;
};
type TabsOptions = Hooked & {
    label: string;
    tabs: TabSpec[];
    value?: string;
    onChange?: (value: string) => void;
};

function tabButton(spec: TabSpec, panelId: string) {
    const tab = hooked(make('button', 'kit-tabs__tab'), spec.test);
    tab.type = 'button';
    tab.id = uid('tab');
    tab.setAttribute('role', 'tab');
    tab.setAttribute('aria-controls', panelId);
    tab.dataset.value = spec.value;
    tab.append(make('span', 'kit-tabs__label', spec.label), make('span', 'kit-tabs__count'));
    return tab;
}

export function tabs(options: TabsOptions): KitTabs {
    const root = hooked(make('div', 'kit-tabs'), options.test) as unknown as KitTabs;
    const list = make('div', 'kit-tabs__list');
    list.setAttribute('role', 'tablist');
    list.setAttribute('aria-label', options.label);
    const panels = new Map<string, HTMLElement>();
    const buttons = options.tabs.map((spec) => {
        const panel = make('div', 'kit-tabs__panel');
        panel.id = uid('tabpanel');
        panel.setAttribute('role', 'tabpanel');
        panels.set(spec.value, panel);
        const tab = tabButton(spec, panel.id);
        panel.setAttribute('aria-labelledby', tab.id);
        tab.addEventListener('click', () => choose(spec.value, true));
        return tab;
    });
    let current = '';
    const choose = (value: string, person: boolean) => {
        const changed = value !== current;
        current = value;
        for (const tab of buttons) {
            const on = tab.dataset.value === value;
            tab.setAttribute('aria-selected', String(on));
            tab.tabIndex = on ? 0 : -1;
            panels.get(tab.dataset.value!)!.hidden = !on;
        }
        if (person && changed) options.onChange?.(value);
    };
    list.addEventListener('keydown', (event) => {
        const at = buttons.findIndex((b) => b.dataset.value === current);
        const to = { ArrowRight: at + 1, ArrowLeft: at - 1, Home: 0, End: buttons.length - 1 }[
            event.key
        ];
        if (to === undefined) return;
        event.preventDefault();
        const next = buttons[(to + buttons.length) % buttons.length];
        next.focus();
        choose(next.dataset.value!, true);
    });
    list.append(...buttons);
    root.append(list, ...panels.values());
    Object.defineProperty(root, 'value', {
        get: () => current,
        set: (v: string) => choose(v, false),
    });
    root.panel = (value) => panels.get(value)!;
    root.setCount = (value, count) => {
        const badge = buttons.find((b) => b.dataset.value === value)
            ?.lastElementChild as HTMLElement;
        badge.textContent = count === null ? '' : String(count);
        badge.hidden = count === null;
    };
    for (const spec of options.tabs) root.setCount(spec.value, spec.count ?? null);
    choose(options.value ?? options.tabs[0].value, false);
    return root;
}
