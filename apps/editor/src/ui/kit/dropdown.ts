// A choice from a list, as a button showing the value and a menu of the choices, the chosen one
// ticked. The choices are asked for each time the menu opens, so a list that changes (the
// document's styles) needs no rebuilding. A null value is mixed: the button says so in italics.
// Arrows, Home, End, Enter and Escape work as in every kit menu. Its trigger holds the value as a
// select does: `value` reads and sets it ('' when mixed), a choice fires `change` on it, and a
// `change` fired after a value is set reports that value, as a select's would.
import './dropdown.css';
import { type Hooked, hooked, make, setAttribute, uid } from './dom';
import { prependIcon } from './icons';
import { menuEntry, menuKeys } from './menu';
import { nameFor, tooltip } from './tooltip';

export interface DropdownChoice {
    value: string;
    label: string;
    /** Listed but not chosen (a blank "nothing written" choice), `reason` its tooltip, or with
     * `says` the line under its label. */
    disabled?: boolean;
    reason?: string;
    says?: boolean;
}

/** The trigger, holding the value as a select does. */
export type KitChoice = HTMLButtonElement & {
    value: string;
    /** The choices its menu lists now, as a select's options. */
    readonly choices: readonly DropdownChoice[];
};

type DropdownOptions = Hooked & {
    label: string;
    choices: () => readonly DropdownChoice[];
    value?: string | null;
    /** Shown before the value: an icon name. */
    icon?: string;
    /** Shown muted while the value is '' and no choice names it: the value in force. */
    placeholder?: string;
    /** A choice made with the keys gives the keyboard back to the text too, as one made with the
     * mouse does: a toolbar's list (kit menu `returns`). */
    returnsKeyboard?: boolean;
    onChange?: (value: string) => void;
};

type KitDropdown = HTMLElement & {
    readonly trigger: KitChoice;
    /** The chosen value, shown by its choice's label or as written; null when mixed. */
    value: string | null;
    /** Shows `label` muted while the value is '' and no choice names it. */
    setPlaceholder(label: string): void;
    /** The choice made last was refused: the value before it is shown again. */
    back(): void;
    /** Disabled, `reason` its tooltip. */
    setDisabled(disabled: boolean, reason?: string): void;
    /** What a choice is for, said after its name in its tooltip. */
    setUse(use: string): void;
};

/** The button: the value, then a chevron. */
function triggerOf(options: DropdownOptions) {
    const trigger = hooked(make('button', 'kit-dropdown__trigger'), options.test) as KitChoice;
    trigger.type = 'button';
    // A combobox: it holds the keyboard as a select does (an editing control of the shell).
    trigger.setAttribute('role', 'combobox');
    trigger.setAttribute('aria-haspopup', 'menu');
    trigger.setAttribute('aria-expanded', 'false');
    trigger.setAttribute('aria-label', options.label);
    tooltip(trigger, options.label);
    const shown = make('span', 'kit-dropdown__value');
    const chevron = make('span', 'kit-dropdown__chevron');
    prependIcon(chevron, 'chevDown');
    trigger.append(shown, chevron);
    if (options.icon) prependIcon(trigger, options.icon);
    return { trigger, shown };
}

/** An empty menu for the trigger; each opening builds one afresh, its keys on its own items. */
function emptyMenu(trigger: HTMLButtonElement, label: string) {
    const list = make('div', 'kit-menu kit-dropdown__menu');
    list.setAttribute('role', 'menu');
    list.setAttribute('aria-label', label);
    list.id = uid('menu');
    list.hidden = true;
    list.tabIndex = -1;
    trigger.setAttribute('aria-controls', list.id);
    return list;
}

/** Places an open menu over the page against its trigger: under it, or over it where the window
 * has more room above and the menu does not fit below, within the window and no higher than the
 * room on its side. Measured from where it stands at the window's corner, so an ancestor that
 * holds fixed boxes (a transform) does not move it. */
export function placeMenu(list: HTMLElement, trigger: HTMLElement) {
    Object.assign(list.style, { position: 'fixed', top: '0px', left: '0px', maxHeight: '' });
    const origin = list.getBoundingClientRect();
    const at = trigger.getBoundingClientRect();
    const gap = parseFloat(getComputedStyle(list).getPropertyValue('--s-1')) || 0;
    const below = innerHeight - at.bottom - gap;
    const above = at.top - gap;
    const down = origin.height <= below || below >= above;
    const room = Math.max(0, down ? below : above);
    const top = down ? at.bottom + gap : at.top - gap - Math.min(origin.height, room);
    const left = Math.max(0, Math.min(at.left, innerWidth - origin.width));
    Object.assign(list.style, {
        top: `${top - origin.top}px`,
        left: `${left - origin.left}px`,
        maxHeight: `${room}px`,
    });
}

/** Opens and closes the menu: a click outside closes it, Escape returns to the trigger. It opens
 * over the page against the trigger (placeMenu), so no container clips it and opening it changes
 * no layout (a toolbar fits its controls to its width, and would move the field away); while it is
 * open it follows the trigger as anything scrolls or the window changes size. */
function menuOf(
    root: HTMLElement,
    trigger: HTMLButtonElement,
    options: DropdownOptions,
    held: { value: string | null },
    choose: (value: string) => void,
) {
    let list = emptyMenu(trigger, options.label);
    const close = (restore: boolean) => {
        if (list.hidden) return;
        list.hidden = true;
        trigger.setAttribute('aria-expanded', 'false');
        document.removeEventListener('pointerdown', outside, true);
        document.removeEventListener('scroll', scrolled, true);
        removeEventListener('resize', resized);
        if (restore) trigger.focus();
    };
    const outside = (event: Event) => {
        if (!root.contains(event.target as Node)) close(false);
    };
    const scrolled = (event: Event) => {
        if (!list.contains(event.target as Node)) placeMenu(list, trigger);
    };
    const resized = () => placeMenu(list, trigger);
    const open = () => {
        const entries = options.choices().map((choice) =>
            menuEntry(
                {
                    ...choice,
                    checked: choice.value === held.value,
                    returns: options.returnsKeyboard,
                    onSelect: () => choose(choice.value),
                },
                close,
            ),
        );
        const fresh = emptyMenu(trigger, options.label);
        list.replaceWith(fresh);
        list = fresh;
        list.append(...entries);
        menuKeys(list, entries, close);
        list.hidden = false;
        placeMenu(list, trigger);
        trigger.setAttribute('aria-expanded', 'true');
        document.addEventListener('pointerdown', outside, true);
        document.addEventListener('scroll', scrolled, true);
        addEventListener('resize', resized);
        const chosen = entries.find((e) => e.getAttribute('aria-checked') === 'true');
        (chosen ?? entries[0] ?? list).focus();
    };
    trigger.addEventListener('click', () => (list.hidden ? open() : close(true)));
    trigger.addEventListener('keydown', (event) => {
        if (event.key !== 'ArrowDown') return;
        event.preventDefault();
        open();
    });
    return { list: () => list, close };
}

/** The trigger's tooltip: its name with what a choice is for, or why it is disabled. */
function tipOf(trigger: HTMLElement, label: string) {
    const said = { use: '', why: '' };
    const tell = (next: Partial<typeof said>) => {
        Object.assign(said, next);
        setAttribute(trigger, 'data-tooltip', said.why || nameFor(label, said.use));
    };
    return { use: (use: string) => tell({ use }), barred: (why: string) => tell({ why }) };
}

export function dropdown(options: DropdownOptions): KitDropdown {
    const root = make('div', 'kit-dropdown') as unknown as KitDropdown;
    const { trigger, shown } = triggerOf(options);
    const held = { value: options.value === undefined ? '' : options.value };
    let placeholder = options.placeholder ?? '';
    const show = () => {
        const value = held.value;
        const named = value === null ? 'Mixed' : options.choices().find((c) => c.value === value);
        const empty = value === '' && !(typeof named === 'object' && named.label);
        const label =
            typeof named === 'string' ? named : empty ? placeholder : (named?.label ?? value);
        if (shown.textContent !== label) shown.textContent = label;
        root.classList.toggle('kit-dropdown--mixed', value === null);
        root.classList.toggle('kit-dropdown--placeholder', empty);
    };
    // As a select's: choosing another value than the one shown fires `change`, whoever set the
    // one shown (the person or the model), and a `change` reports the value shown.
    let before = held.value;
    const menu = menuOf(root, trigger, options, held, (value) => {
        if (value === held.value) return;
        before = held.value;
        held.value = value;
        show();
        trigger.dispatchEvent(new Event('change', { bubbles: true }));
    });
    trigger.addEventListener('change', () => {
        if (held.value !== null) options.onChange?.(held.value);
    });
    root.append(trigger, menu.list());
    const set = (next: string | null) => {
        held.value = next;
        show();
    };
    Object.defineProperties(trigger, {
        value: { get: () => held.value ?? '', set },
        choices: { get: options.choices },
    });
    Object.defineProperties(root, {
        trigger: { value: trigger },
        value: { get: () => held.value, set },
    });
    root.back = () => set(before);
    root.setPlaceholder = (label) => {
        placeholder = label;
        show();
    };
    const tip = tipOf(trigger, options.label);
    root.setDisabled = (disabled, reason = '') => {
        if (trigger.disabled !== disabled) trigger.disabled = disabled;
        tip.barred(disabled ? reason : '');
        if (disabled) menu.close(false);
    };
    root.setUse = tip.use;
    show();
    return root;
}
