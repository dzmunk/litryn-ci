// A menu bar: a row of menu buttons, each opening its menu below it. While a
// menu is open, pointing at another button opens that one instead; Left and Right move between
// the buttons, and between open menus; Escape closes the menu and returns focus to its button; a
// press outside the bar closes it. Opened from the keyboard, a menu takes focus on its first
// item; used with the pointer, the bar never takes focus, so the text keeps its caret (and any
// pending typing) and Escape still closes the menu. Choosing an item returns focus to where it
// was before the menu opened. Items come from a function the bar asks again on `refresh`, and
// each item's label, keys, state and visibility are updated in place in every menu, open or
// not, so a menu follows the state it shows and an open one keeps focus.
import './menu.css';
import './menu_bar.css';
import { type Hooked, hooked, make, uid } from './dom';
import { type MenuItem, applyMenuItem, menuEntry, menuKeys } from './menu';

type MenuBarMenu = Hooked & { label: string; items: () => MenuItem[] };
export type KitMenuBar = HTMLElement & {
    /** Updates every item from its menu's `items`. */
    refresh(): void;
    /** Closes the open menu without moving focus (a press in the page). */
    close(): void;
    readonly isOpen: boolean;
};

interface Part {
    menu: MenuBarMenu;
    wrap: HTMLElement;
    trigger: HTMLButtonElement;
    list: HTMLElement;
    entries: HTMLButtonElement[];
}

function buildPart(menu: MenuBarMenu, close: (restore: boolean) => void): Part {
    const trigger = hooked(make('button', 'kit-menu-bar__trigger', menu.label), menu.test);
    trigger.type = 'button';
    trigger.setAttribute('role', 'menuitem');
    trigger.setAttribute('aria-haspopup', 'menu');
    trigger.setAttribute('aria-expanded', 'false');
    const list = make('div', 'kit-menu kit-menu-bar__list');
    list.setAttribute('role', 'menu');
    list.setAttribute('aria-label', menu.label);
    list.id = uid('menu');
    list.hidden = true;
    list.tabIndex = -1;
    trigger.setAttribute('aria-controls', list.id);
    const wrap = make('div', 'kit-menu-bar__menu');
    wrap.append(trigger, list);
    const entries: HTMLButtonElement[] = [];
    for (const item of menu.items()) {
        if (item === 'separator') {
            const rule = make('div', 'kit-menu__separator');
            rule.setAttribute('role', 'separator');
            list.append(rule);
            continue;
        }
        const entry = menuEntry(item, close);
        entries.push(entry);
        list.append(entry);
    }
    menuKeys(list, entries, close);
    return { menu, wrap, trigger, list, entries };
}

interface Moves {
    /** The open menu, or null. */
    current(): Part | null;
    show(part: Part, keyboard: boolean): void;
    close(restore: boolean): void;
    /** Makes a button the bar's one tab stop and focuses it. */
    rove(part: Part): void;
    step(part: Part, by: -1 | 1): Part;
}

function wirePart(part: Part, moves: Moves) {
    const by = (key: string) => (key === 'ArrowLeft' ? -1 : key === 'ArrowRight' ? 1 : 0);
    // The pointer leaves focus where it is (see the top).
    const keep = (event: Event) => event.preventDefault();
    part.trigger.addEventListener('pointerdown', keep);
    part.list.addEventListener('pointerdown', keep);
    // A menu that pointing opened stays open when its button is then pressed.
    let pointed = false;
    part.trigger.addEventListener('click', (event) => {
        if (moves.current() === part && !pointed) moves.close(true);
        else moves.show(part, event.detail === 0);
        pointed = false;
    });
    part.trigger.addEventListener('pointerenter', () => {
        const now = moves.current();
        if (!now || now === part) return;
        pointed = true;
        moves.show(part, false);
    });
    part.trigger.addEventListener('pointerleave', () => (pointed = false));
    part.trigger.addEventListener('keydown', (event) => {
        const move = by(event.key);
        if (event.key === 'ArrowDown') moves.show(part, true);
        else if (move) {
            const next = moves.step(part, move);
            moves.rove(next);
            next.trigger.focus();
        } else return;
        event.preventDefault();
    });
    part.list.addEventListener('keydown', (event) => {
        const move = by(event.key);
        if (!move) return;
        event.preventDefault();
        moves.show(moves.step(part, move), true);
    });
}

// While a menu is open: a press outside the bar, or Escape with focus outside it, closes it.
function dismissal(bar: HTMLElement, close: () => void) {
    const outside = (event: Event) => {
        if (!bar.contains(event.target as Node)) close();
    };
    const escape = (event: KeyboardEvent) => {
        if (event.key !== 'Escape' || bar.contains(event.target as Node)) return;
        event.preventDefault();
        close();
    };
    return (on: boolean) => {
        const change = on ? document.addEventListener : document.removeEventListener;
        change.call(document, 'pointerdown', outside, true);
        change.call(document, 'keydown', escape as EventListener, true);
    };
}

function refreshPart(part: Part) {
    const items = part.menu.items().filter((item) => item !== 'separator');
    items.forEach((item, k) => part.entries[k] && applyMenuItem(part.entries[k], item));
}

export function menuBar(options: { label: string; menus: MenuBarMenu[] }): KitMenuBar {
    const bar = make('div', 'kit-menu-bar') as unknown as KitMenuBar;
    bar.setAttribute('role', 'menubar');
    bar.setAttribute('aria-label', options.label);
    let open: Part | null = null;
    let before: HTMLElement | null = null;
    const listen = dismissal(bar, () => close(false));
    function close(restore: boolean) {
        const was = open;
        if (!was) return;
        open = null;
        was.list.hidden = true;
        was.trigger.setAttribute('aria-expanded', 'false');
        listen(false);
        if (restore) (before?.isConnected ? before : was.trigger).focus();
    }
    const parts = options.menus.map((menu) => buildPart(menu, close));
    function show(part: Part, keyboard: boolean) {
        if (open === part) return;
        const focused = bar.contains(document.activeElement);
        // Moving between open menus keeps the place focus returns to.
        if (!focused) before = document.activeElement as HTMLElement | null;
        else if (!open) before = null;
        if (before === document.body) before = null;
        close(false);
        refreshPart(part);
        open = part;
        part.list.hidden = false;
        part.trigger.setAttribute('aria-expanded', 'true');
        listen(true);
        rove(part);
        const first = part.entries.find((e) => !e.disabled && !e.hidden);
        if (keyboard) (first ?? part.list).focus();
        else if (focused) part.list.focus();
    }
    // One tab stop: the button last used.
    function rove(part: Part) {
        for (const p of parts) p.trigger.tabIndex = p === part ? 0 : -1;
    }
    const step = (part: Part, by: number) =>
        parts[(parts.indexOf(part) + by + parts.length) % parts.length]!;
    for (const part of parts) wirePart(part, { current: () => open, show, close, rove, step });
    bar.append(...parts.map((part) => part.wrap));
    rove(parts[0]!);
    bar.refresh = () => parts.forEach(refreshPart);
    bar.close = () => close(false);
    Object.defineProperty(bar, 'isOpen', { get: () => open !== null });
    return bar;
}
