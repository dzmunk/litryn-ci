// An icon group: adjoining icon buttons that each stay pressed on their own (Strong, Emphasis,
// Underline, Strike), one Tab stop whose arrows move between them. Each button says pressed,
// not pressed or mixed (a selection partly so), and reports a press through onToggle.
import iconGroupCss from './icon_group.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Pressed, toggleButton } from './button';
import { type Hooked, hooked, make } from './dom';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(iconGroupCss);

type IconToggle = Hooked & {
    value: string;
    label: string;
    icon: string;
    /** The shortcut, shown in the tooltip after the label. */
    keys?: string;
};
type KitIconGroup = HTMLElement & {
    /** Shows each button's state by its value; an absent value is not pressed. */
    show(pressed: Readonly<Record<string, Pressed>>): void;
    /** Why its buttons cannot be used now (barred.ts); '' where they can. */
    setDisabled(why: string): void;
};

export function iconGroup(
    options: Hooked & {
        label: string;
        items: IconToggle[];
        onToggle?: (value: string, pressed: boolean) => void;
    },
): KitIconGroup {
    const group = hooked(make('div', 'kit-icon-group'), options.test) as unknown as KitIconGroup;
    group.setAttribute('role', 'toolbar');
    group.setAttribute('aria-label', options.label);
    const buttons = options.items.map((item, k) => {
        const b = toggleButton({
            label: item.label,
            icon: item.icon,
            iconOnly: true,
            variant: 'quiet',
            test: item.test,
            title: item.keys ? `${item.label} (${item.keys})` : item.label,
            onToggle: (on) => options.onToggle?.(item.value, on),
        });
        b.dataset.value = item.value;
        b.tabIndex = k ? -1 : 0;
        return b;
    });
    group.addEventListener('keydown', (event) => {
        const step = { ArrowRight: 1, ArrowLeft: -1 }[event.key];
        const live = buttons.filter((b) => !b.disabled);
        const at = live.indexOf(document.activeElement as (typeof buttons)[number]);
        if (!step || at < 0) return;
        event.preventDefault();
        const next = live[(at + step + live.length) % live.length];
        for (const b of buttons) b.tabIndex = b === next ? 0 : -1;
        next.focus();
    });
    group.append(...buttons);
    group.show = (pressed) => {
        for (const b of buttons) b.pressed = pressed[b.dataset.value!] ?? false;
    };
    group.setDisabled = (why) => buttons.forEach((b) => b.setDisabled(why));
    return group;
}
