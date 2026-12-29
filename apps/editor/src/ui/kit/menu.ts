// Menus: a list of items (label, shortcut, tick), opened by a menu button or as a context menu.
// Arrows, Home and End move; Enter chooses; Escape closes and returns focus; Tab closes. An item
// may hold a menu of its own, which opens beside it.
import { bar } from './barred';
import './menu.css';
import { type ButtonOptions, type KitButton, button } from './button';
import { type Hooked, RETURN_KEYBOARD, hooked, make, setAttribute, uid } from './dom';
import { standAt } from './stand_at';
import { standsOpen } from './stands_open';

type Entry = Hooked & {
    label: string;
    shortcut?: string;
    /** Why it cannot be chosen now (barred.ts); '' where it can. */
    disabled?: string;
    /** The reason stands under the label instead, read before the item is tried. */
    says?: boolean;
    checked?: boolean | 'mixed';
    hidden?: boolean;
    /** The command it runs, written as `data-command-id` for the app's own guards. */
    command?: string;
    /** Chosen with the keys, it gives the keyboard back to the text too, as a choice made
     * with the mouse does: an item of a toolbar's, as Word's ribbon leaves the keyboard. */
    returns?: boolean;
    /** The menu it opens beside it, instead of running anything. */
    items?: MenuItem[];
    onSelect?: () => void;
};
/** An entry, a line between entries, or what the menu says of its subject, not to be chosen. */
export type MenuItem = Entry | 'separator' | { note: string };
type Close = (restore: boolean) => void;
const isEntry = (item: MenuItem): item is Entry => typeof item === 'object' && 'label' in item;

/** A menu an item opens beside it. */
interface Submenu {
    list: HTMLElement;
    entries: HTMLButtonElement[];
    /** Opened with the keys, it takes the keyboard. */
    open(keyboard: boolean): void;
    shut: Close;
}
const submenus = new WeakMap<HTMLButtonElement, Submenu>();

/** Writes an item's label, keys and state onto its button, changing only what differs, so an
 * open menu can follow the state it shows without losing focus. */
function applyMenuItem(b: HTMLButtonElement, item: Entry) {
    const label = b.querySelector('.kit-menu__label')!;
    if (label.textContent !== item.label) label.textContent = item.label;
    let keys = b.querySelector('.kit-menu__shortcut');
    if (item.shortcut && !keys) b.append((keys = make('kbd', 'kit-menu__shortcut')));
    if (keys && keys.textContent !== (item.shortcut ?? '')) keys.textContent = item.shortcut ?? '';
    bar(b, item.disabled ?? '');
    const said = item.says ? (item.disabled ?? '') : '';
    let note = b.querySelector('.kit-menu__note');
    if (said && !note) b.append((note = make('span', 'kit-menu__note')));
    if (!said) note?.remove();
    else if (note!.textContent !== said) note!.textContent = said;
    if (b.hasAttribute('data-says') !== !!said) b.toggleAttribute('data-says', !!said);
    setAttribute(b, 'role', item.checked === undefined ? 'menuitem' : 'menuitemcheckbox');
    if (item.checked === undefined) b.removeAttribute('aria-checked');
    else setAttribute(b, 'aria-checked', String(item.checked));
    if (b.hidden !== !!item.hidden) b.hidden = !!item.hidden;
    const beside = submenus.get(b);
    if (!beside) return;
    refreshEntries(beside.entries, item.items ?? []);
    if (b.disabled || b.hidden) beside.shut(false);
}

/** Writes a menu's items as they are now onto the buttons made for them. */
export function refreshEntries(entries: readonly HTMLButtonElement[], items: MenuItem[]) {
    const shown = items.filter(isEntry);
    shown.forEach((item, k) => entries[k] && applyMenuItem(entries[k], item));
}

/** A menu item's button: choosing it closes the menu, then runs it, or opens the menu it holds. */
export function menuEntry(item: Entry, close: Close) {
    const b = hooked(make('button', 'kit-menu__item'), item.test);
    b.type = 'button';
    b.tabIndex = -1;
    b.append(make('span', 'kit-menu__label'));
    if (item.command) b.dataset.commandId = item.command;
    applyMenuItem(b, item);
    b.addEventListener('click', (event) => {
        const beside = submenus.get(b);
        if (beside) return beside.open(event.detail === 0);
        // A choice made with the mouse gives the keyboard back to where the person was editing
        // (a dialog keeps it), before it runs, so what is typed next follows it; one made with
        // the keys returns it to the menu's control, unless the item `returns` it too.
        const back = (event.detail > 0 || !!item.returns) && !b.closest('dialog');
        // Sent while the menu is still in the page, for the shell to hear.
        if (back) b.dispatchEvent(new Event(RETURN_KEYBOARD, { bubbles: true }));
        close(!back);
        item.onSelect?.();
    });
    return b;
}

/** Arrows, Home and End move among the enabled, shown items; Enter chooses; Escape closes and
 * returns focus; Tab closes. */
export function menuKeys(list: HTMLElement, entries: HTMLButtonElement[], close: Close) {
    list.addEventListener('keydown', (event) => {
        const live = entries.filter((e) => !e.disabled && !e.hidden);
        const at = live.indexOf(document.activeElement as HTMLButtonElement);
        const go = (k: number) => {
            shutSubmenus(entries);
            live[(k + live.length) % live.length]?.focus();
        };
        if (event.key === 'ArrowDown') go(at + 1);
        else if (event.key === 'ArrowUp') go(at - 1);
        else if (event.key === 'Home') go(0);
        else if (event.key === 'End') go(live.length - 1);
        // Enter activates on keydown; Space stays the button's own (on keyup, after which the
        // menu has closed), so its keyup never lands on the trigger and reopens the menu.
        else if (event.key === 'Enter' && at >= 0) live[at].click();
        else if (event.key === 'ArrowRight' && at >= 0 && submenus.has(live[at]))
            submenus.get(live[at])!.open(true);
        else if (event.key === 'Escape') close(true);
        else if (event.key === 'Tab') close(false);
        else return;
        event.preventDefault();
        event.stopPropagation();
    });
}

/** An empty menu, `className` its look. */
export function menuBox(label: string, className = 'kit-menu') {
    const list = make('div', className);
    list.setAttribute('role', 'menu');
    list.setAttribute('aria-label', label);
    // It takes the keyboard itself where no item can be chosen: it still takes Escape.
    list.tabIndex = -1;
    return list;
}

/** Puts a menu's items in its list, separators among them; the items' buttons in order. `leave`
 * is what Escape and Tab do, where that is not to close the whole menu. */
export function menuEntries(list: HTMLElement, items: MenuItem[], close: Close, leave = close) {
    const entries: HTMLButtonElement[] = [];
    for (const item of items) {
        if (item === 'separator') {
            const hr = make('div', 'kit-menu__separator');
            hr.setAttribute('role', 'separator');
            list.append(hr);
            continue;
        }
        if (!isEntry(item)) {
            list.append(make('p', 'kit-menu__said', item.note));
            continue;
        }
        const b = menuEntry(item, close);
        entries.push(b);
        list.append(b);
        if (item.items) list.append(submenu(b, item, close).list);
    }
    menuKeys(list, entries, leave);
    pointed(entries);
    return entries;
}

/** Focuses the first item that can be chosen, or the menu itself. */
export const focusFirst = (list: HTMLElement, entries: readonly HTMLButtonElement[]) =>
    (entries.find((e) => !e.disabled && !e.hidden) ?? list).focus();

/** Stands an open submenu beside its item, level with it: right of its menu, or left of it where
 * the window has no room there, and within the window. */
function placeBeside(list: HTMLElement, item: HTMLElement) {
    Object.assign(list.style, { top: '0px', left: '0px' });
    const origin = list.getBoundingClientRect();
    const menu = item.parentElement!.getBoundingClientRect();
    const right = menu.right + origin.width <= innerWidth;
    const left = right ? menu.right : Math.max(0, menu.left - origin.width);
    const level = Math.min(item.getBoundingClientRect().top, innerHeight - origin.height);
    Object.assign(list.style, {
        top: `${Math.max(0, level) - origin.top}px`,
        left: `${left - origin.left}px`,
    });
}

/** The menu `item` opens beside its button `b`: as it is chosen or the pointer reaches it, or on
 * its first item with Right. Left and Escape close it alone. */
function submenu(b: HTMLButtonElement, item: Entry, close: Close): Submenu {
    const list = menuBox(item.label, 'kit-menu kit-menu--beside');
    list.id = uid('menu');
    list.hidden = true;
    b.setAttribute('aria-haspopup', 'menu');
    b.setAttribute('aria-controls', list.id);
    b.setAttribute('aria-expanded', 'false');
    const shut = (restore: boolean) => {
        if (list.hidden) return;
        const held = list.contains(document.activeElement);
        list.hidden = true;
        b.setAttribute('aria-expanded', 'false');
        if (restore || held) b.focus();
    };
    const entries = menuEntries(
        list,
        item.items!,
        (restore) => {
            shut(false);
            close(restore);
        },
        (restore) => {
            shut(restore);
            if (!restore) close(false);
        },
    );
    list.addEventListener('keydown', (event) => {
        if (event.key !== 'ArrowLeft') return;
        event.preventDefault();
        event.stopPropagation();
        shut(true);
    });
    const beside: Submenu = {
        list,
        entries,
        open(keyboard) {
            if (b.disabled) return;
            if (list.hidden) {
                list.hidden = false;
                b.setAttribute('aria-expanded', 'true');
                placeBeside(list, b);
            }
            if (keyboard) focusFirst(list, entries);
        },
        shut,
    };
    submenus.set(b, beside);
    return beside;
}

/** Closes the submenus of a menu that closes. */
export const shutSubmenus = (entries: readonly HTMLButtonElement[]) =>
    entries.forEach((b) => submenus.get(b)?.shut(false));

/** How long the pointer may cross other items on its way into an open submenu. */
const CROSSING = 300;

/** A menu's submenus follow the pointer: one opens as it reaches its item, and closes once it
 * rests on another. */
function pointed(entries: readonly HTMLButtonElement[]) {
    if (!entries.some((b) => submenus.has(b))) return;
    let leaving = 0;
    for (const b of entries) {
        const own = submenus.get(b);
        b.addEventListener('pointerenter', () => {
            const others = entries.filter((each) => each !== b);
            clearTimeout(leaving);
            if (own) shutSubmenus(others);
            else leaving = window.setTimeout(() => shutSubmenus(others), CROSSING);
            own?.open(false);
        });
        own?.list.addEventListener('pointerenter', () => clearTimeout(leaving));
    }
}

function menuList(items: MenuItem[], label: string, close: Close) {
    const list = menuBox(label);
    const entries = menuEntries(list, items, close);
    return { list, entries, first: () => focusFirst(list, entries) };
}

type KitMenuButton = HTMLElement & {
    trigger: KitButton;
    /** The open menu's items follow what they show; a closed one's are read as it opens. */
    refresh(): void;
};

/** A button opening a menu, which stands against it (stand_at.ts): Enter, Space or Down open it on
 * its first item; a click outside closes it. Items that follow a state come from a function. */
export function menuButton(
    options: ButtonOptions & { items: MenuItem[] | (() => MenuItem[]) },
): KitMenuButton {
    const wrap = make('div', 'kit-menu__anchor') as unknown as KitMenuButton;
    const items = () => (typeof options.items === 'function' ? options.items() : options.items);
    const trigger = button({ ...options, onClick: undefined });
    trigger.setAttribute('aria-haspopup', 'menu');
    trigger.setAttribute('aria-expanded', 'false');
    let standing: AbortController | undefined;
    const close = (restore: boolean) => {
        if (menu.list.hidden) return;
        shutSubmenus(menu.entries);
        menu.list.hidden = true;
        trigger.setAttribute('aria-expanded', 'false');
        standing?.abort();
        if (restore) trigger.focus();
    };
    const menu = menuList(items(), options.label, close);
    menu.list.hidden = true;
    menu.list.id = uid('menu');
    trigger.setAttribute('aria-controls', menu.list.id);
    const open = () => {
        refreshEntries(menu.entries, items());
        menu.list.hidden = false;
        trigger.setAttribute('aria-expanded', 'true');
        standing = standAt(menu.list, trigger, wrap, () => close(false));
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
    wrap.refresh = () => {
        if (!menu.list.hidden) refreshEntries(menu.entries, items());
    };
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
    let standing: AbortController | undefined;
    const close = (restore: boolean) => {
        current?.remove();
        current = null;
        standing?.abort();
        if (restore) target.focus();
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
        standing = standsOpen(menu.list, menu.list, () => close(false));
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
