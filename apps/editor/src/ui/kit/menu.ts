// Menus: a list of items (label, shortcut, tick), opened by a menu button or as a context menu.
// Arrows, Home and End move; Enter chooses; Escape closes and returns focus; Tab closes.
import './menu.css';
import { type ButtonOptions, type KitButton, button } from './button';
import { type Hooked, RETURN_KEYBOARD, hooked, make, uid } from './dom';

export type MenuItem =
    | (Hooked & {
          label: string;
          shortcut?: string;
          disabled?: boolean;
          /** Why the item is disabled, as its tooltip. */
          reason?: string;
          checked?: boolean | 'mixed';
          hidden?: boolean;
          /** The command it runs, written as `data-command-id` for the app's own guards. */
          command?: string;
          /** Chosen with the keys, it gives the keyboard back to the text too, as a choice made
           * with the mouse does: an item of a toolbar's, as Word's ribbon leaves the keyboard. */
          returns?: boolean;
          onSelect: () => void;
      })
    | 'separator';
type Close = (restore: boolean) => void;
type Entry = Exclude<MenuItem, 'separator'>;

/** Writes an item's label, keys and state onto its button, changing only what differs, so an
 * open menu can follow the state it shows without losing focus. */
export function applyMenuItem(b: HTMLButtonElement, item: Entry) {
    const label = b.querySelector('.kit-menu__label')!;
    if (label.textContent !== item.label) label.textContent = item.label;
    let keys = b.querySelector('.kit-menu__shortcut');
    if (item.shortcut && !keys) b.append((keys = make('kbd', 'kit-menu__shortcut')));
    if (keys && keys.textContent !== (item.shortcut ?? '')) keys.textContent = item.shortcut ?? '';
    if (b.disabled !== !!item.disabled) b.disabled = !!item.disabled;
    const reason = item.disabled ? (item.reason ?? '') : '';
    if (b.title !== reason) b.title = reason;
    if (item.checked !== undefined && b.getAttribute('aria-checked') !== String(item.checked))
        b.setAttribute('aria-checked', String(item.checked));
    if (b.hidden !== !!item.hidden) b.hidden = !!item.hidden;
}

/** A menu item's button: choosing it closes the menu, then runs it. */

export function menuEntry(item: Entry, close: Close) {
    const b = hooked(make('button', 'kit-menu__item'), item.test);
    b.type = 'button';
    b.tabIndex = -1;
    b.setAttribute('role', item.checked === undefined ? 'menuitem' : 'menuitemcheckbox');
    b.append(make('span', 'kit-menu__label'));
    if (item.command) b.dataset.commandId = item.command;
    applyMenuItem(b, item);
    b.addEventListener('click', (event) => {
        // A choice made with the mouse gives the keyboard back to where the person was editing
        // (a dialog keeps it), before it runs, so what is typed next follows it; one made with
        // the keys returns it to the menu's control, unless the item `returns` it too.
        const back = (event.detail > 0 || !!item.returns) && !b.closest('dialog');
        close(!back);
        if (back) b.dispatchEvent(new Event(RETURN_KEYBOARD, { bubbles: true }));
        item.onSelect();
    });
    return b;
}

/** Arrows, Home and End move among the enabled, shown items; Enter chooses; Escape closes and
 * returns focus; Tab closes. */
export function menuKeys(list: HTMLElement, entries: HTMLButtonElement[], close: Close) {
    list.addEventListener('keydown', (event) => {
        const live = entries.filter((e) => !e.disabled && !e.hidden);
        const at = live.indexOf(document.activeElement as HTMLButtonElement);
        const go = (k: number) => live[(k + live.length) % live.length]?.focus();
        if (event.key === 'ArrowDown') go(at + 1);
        else if (event.key === 'ArrowUp') go(at - 1);
        else if (event.key === 'Home') go(0);
        else if (event.key === 'End') go(live.length - 1);
        // Enter activates on keydown; Space stays the button's own (on keyup, after which the
        // menu has closed), so its keyup never lands on the trigger and reopens the menu.
        else if (event.key === 'Enter' && at >= 0) live[at].click();
        else if (event.key === 'Escape') close(true);
        else if (event.key === 'Tab') close(false);
        else return;
        event.preventDefault();
        event.stopPropagation();
    });
}

function menuList(items: MenuItem[], label: string, close: Close) {
    const list = make('div', 'kit-menu');
    list.setAttribute('role', 'menu');
    list.setAttribute('aria-label', label);
    const entries: HTMLButtonElement[] = [];
    for (const item of items) {
        if (item === 'separator') {
            const hr = make('div', 'kit-menu__separator');
            hr.setAttribute('role', 'separator');
            list.append(hr);
            continue;
        }
        const b = menuEntry(item, close);
        entries.push(b);
        list.append(b);
    }
    menuKeys(list, entries, close);
    // The first item that can be chosen, or the menu itself when none can: it still takes Escape.
    list.tabIndex = -1;
    const first = () => (entries.find((e) => !e.disabled && !e.hidden) ?? list).focus();
    return { list, first };
}

/** A button opening a menu below it: Enter, Space or Down open it on its first item; a click
 * outside closes it. */
export function menuButton(
    options: ButtonOptions & { items: MenuItem[] },
): HTMLElement & { trigger: KitButton } {
    const wrap = make('div', 'kit-menu__anchor') as unknown as HTMLElement & { trigger: KitButton };
    const trigger = button({ ...options, onClick: undefined });
    trigger.setAttribute('aria-haspopup', 'menu');
    trigger.setAttribute('aria-expanded', 'false');
    const close = (restore: boolean) => {
        if (menu.list.hidden) return;
        menu.list.hidden = true;
        trigger.setAttribute('aria-expanded', 'false');
        document.removeEventListener('pointerdown', outside, true);
        if (restore) trigger.focus();
    };
    const outside = (event: Event) => {
        if (!wrap.contains(event.target as Node)) close(false);
    };
    const menu = menuList(options.items, options.label, close);
    menu.list.hidden = true;
    menu.list.id = uid('menu');
    trigger.setAttribute('aria-controls', menu.list.id);
    const open = () => {
        menu.list.hidden = false;
        trigger.setAttribute('aria-expanded', 'true');
        document.addEventListener('pointerdown', outside, true);
        menu.first();
    };
    trigger.addEventListener('click', () => (menu.list.hidden ? open() : close(true)));
    trigger.addEventListener('keydown', (event) => {
        if (event.key === 'ArrowDown') {
            event.preventDefault();
            open();
        }
    });
    wrap.append(trigger, menu.list);
    wrap.trigger = trigger;
    return wrap;
}

/** A context menu for `target`: the context-menu click, or Shift+F10 and the Menu key, open it
 * at the pointer or the target's corner. */
export function contextMenu(
    target: HTMLElement,
    label: string,
    items: () => MenuItem[],
    options: Hooked = {},
) {
    let current: HTMLElement | null = null;
    const close = (restore: boolean) => {
        current?.remove();
        current = null;
        document.removeEventListener('pointerdown', outside, true);
        if (restore) target.focus();
    };
    const outside = (event: Event) => {
        if (current && !current.contains(event.target as Node)) close(false);
    };
    const open = (x: number, y: number) => {
        close(false);
        const menu = menuList(items(), label, close);
        current = hooked(menu.list, options.test);
        current.classList.add('kit-menu--context');
        // Within an open modal dialog, the rest of the page is inert: the menu stands in it.
        (target.closest('dialog[open]') ?? document.body).append(current);
        // Kept within the window: opened from the keyboard at a tall target's foot, or near an
        // edge, it stands where it can be seen.
        const box = current.getBoundingClientRect();
        const left = Math.max(0, Math.min(x, innerWidth - box.width));
        const top = Math.max(0, Math.min(y, innerHeight - box.height));
        Object.assign(current.style, { left: `${left}px`, top: `${top}px` });
        document.addEventListener('pointerdown', outside, true);
        menu.first();
    };
    target.addEventListener('contextmenu', (event) => {
        event.preventDefault();
        open(event.clientX, event.clientY);
    });
    target.addEventListener('keydown', (event) => {
        if ((event.key === 'F10' && event.shiftKey) || event.key === 'ContextMenu') {
            event.preventDefault();
            const r = target.getBoundingClientRect();
            open(r.left, r.bottom);
        }
    });
    return { open, close: () => close(false) };
}
