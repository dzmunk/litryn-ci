// A status bar item: an icon and a short text. Its control is a button only when it acts; with a
// detail it opens a small popover beside it holding that detail (Escape or a click elsewhere
// closes it).
import statusItemCss from './status_item.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Hooked, hooked, make } from './dom';
import { prependIcon } from './icons';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(statusItemCss);

type KitStatusItem = HTMLElement & {
    setText(text: string): void;
    setDetail(text: string | null): void;
};
type StatusOptions = Hooked & {
    label: string;
    text: string;
    icon?: string;
    detail?: string;
    detailTest?: string;
    onClick?: () => void;
};

function detailPopover(item: HTMLElement, label: string, test: string | undefined) {
    const pop = hooked(make('div', 'kit-status-item__detail'), test);
    pop.setAttribute('role', 'dialog');
    pop.setAttribute('aria-label', label);
    pop.hidden = true;
    const close = (event?: Event) => {
        const target = event?.target as Node | undefined;
        if (target && (item.contains(target) || pop.contains(target))) return;
        pop.hidden = true;
        item.setAttribute('aria-expanded', 'false');
        document.removeEventListener('pointerdown', close, true);
    };
    const toggle = () => {
        if (!pop.hidden) return close();
        pop.hidden = false;
        item.setAttribute('aria-expanded', 'true');
        document.addEventListener('pointerdown', close, true);
    };
    for (const part of [item, pop])
        part.addEventListener('keydown', (event) => {
            if (event.key === 'Escape' && !pop.hidden) close();
        });
    return { pop, toggle };
}

export function statusItem(options: StatusOptions): KitStatusItem {
    const acts = !!options.onClick || options.detail !== undefined;
    const item = make('span', 'kit-status-item') as KitStatusItem;
    const control = hooked(
        make(acts ? 'button' : 'span', 'kit-status-item__control'),
        options.test,
    );
    if (control instanceof HTMLButtonElement) control.type = 'button';
    control.setAttribute('aria-label', options.label);
    if (options.icon) prependIcon(control, options.icon);
    const text = make('span', 'kit-status-item__text', options.text);
    control.append(text);
    item.append(control);
    item.setText = (value) => {
        text.textContent = value;
    };
    // The detail is the control's sibling, so a click inside it is not a click on the control.
    const popover =
        options.detail !== undefined
            ? detailPopover(control, options.label, options.detailTest)
            : null;
    if (popover) {
        control.setAttribute('aria-haspopup', 'dialog');
        control.setAttribute('aria-expanded', 'false');
        item.append(popover.pop);
    }
    item.setDetail = (value) => {
        if (popover) popover.pop.textContent = value ?? '';
    };
    item.setDetail(options.detail ?? null);
    control.addEventListener('click', () => {
        popover?.toggle();
        options.onClick?.();
    });
    return item;
}
