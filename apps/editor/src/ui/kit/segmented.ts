// A segmented control: one of a few choices as adjoining buttons (a radio group).
import './segmented.css';
import { button, type KitButton } from './button';
import { type Hooked, flag, hooked, make, setAttribute } from './dom';
import { type KitField, fieldShell } from './field';

export type Choice = Hooked & { value: string; label: string; icon?: string; title?: string };
type KitSegmented = HTMLElement & {
    value: string | null;
    /** Whether its buttons are disabled, as a control's. */
    disabled: boolean;
    setDisabled(disabled: boolean): void;
    /** One choice cannot be made, `reason` its tooltip; '' where it can. */
    refuse(value: string, reason: string): void;
};
type SegmentedOptions = Hooked & {
    label: string;
    choices: Choice[];
    value?: string | null;
    iconOnly?: boolean;
    onChange?: (value: string) => void;
};

function choiceButton(choice: Choice, iconOnly: boolean | undefined) {
    const b = button({
        label: choice.label,
        icon: choice.icon,
        iconOnly: iconOnly && !!choice.icon,
        variant: 'quiet',
        test: choice.test,
        title: choice.title,
    });
    b.setAttribute('role', 'radio');
    b.dataset.value = choice.value;
    return b;
}

/** Arrows move the choice and Tab leaves the group. A null value is mixed: nothing is chosen. */
export function segmented(options: SegmentedOptions): KitSegmented {
    const group = hooked(make('div', 'kit-segmented'), options.test) as unknown as KitSegmented;
    group.setAttribute('role', 'radiogroup');
    group.setAttribute('aria-label', options.label);
    let current: string | null = null;
    const pick = (value: string | null, person: boolean) => {
        const changed = value !== current;
        current = value;
        // Written only where they change: a model showing the same value again changes nothing.
        for (const b of buttons) {
            const on = b.dataset.value === value;
            if (b.getAttribute('aria-checked') !== String(on))
                b.setAttribute('aria-checked', String(on));
            // One stop for Tab: the chosen button, or the first when mixed.
            const stop = on || (value === null && b === buttons[0]) ? 0 : -1;
            if (b.tabIndex !== stop) b.tabIndex = stop;
        }
        flag(group, 'mixed', value === null);
        if (person && changed && value !== null) options.onChange?.(value);
    };
    const buttons: KitButton[] = options.choices.map((choice) => {
        const b = choiceButton(choice, options.iconOnly);
        b.addEventListener('click', () => pick(choice.value, true));
        b.addEventListener('keydown', (event) => arrow(event, b));
        return b;
    });
    const arrow = (event: KeyboardEvent, from: KitButton) => {
        const step = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 }[event.key];
        if (!step) return;
        event.preventDefault();
        const live = buttons.filter((x) => !x.disabled);
        const next = live[(live.indexOf(from) + step + live.length) % live.length];
        next.focus();
        pick(next.dataset.value!, true);
    };
    group.append(...buttons);
    Object.defineProperty(group, 'value', {
        get: () => current,
        set: (value: string | null) => pick(value, false),
    });
    group.setDisabled = (disabled) => {
        for (const b of buttons) b.disabled = disabled;
    };
    const names = new Map(buttons.map((b) => [b, b.dataset.tooltip ?? '']));
    group.refuse = (value, reason) => {
        const b = buttons.find((each) => each.dataset.value === value);
        if (!b) return;
        if (b.disabled !== !!reason) b.disabled = !!reason;
        setAttribute(b, 'data-tooltip', reason || names.get(b)!);
    };
    Object.defineProperty(group, 'disabled', {
        get: () => buttons.every((b) => b.disabled),
        set: group.setDisabled,
    });
    pick(options.value === undefined ? (options.choices[0]?.value ?? null) : options.value, false);
    return group;
}

/** A segmented control as a field: its icons spread across the row, the label its accessible name
 * (a panel's alignment). A mixed field chooses none. */
export function segmentedField(options: SegmentedOptions): KitField<KitSegmented> {
    const group = segmented({ ...options, test: undefined, iconOnly: true });
    group.classList.add('kit-segmented--spread');
    const field = fieldShell(options.label, group, options.test);
    field.element.classList.add('kit-field--compact');
    const mixed = field.setMixed;
    return Object.assign(field, {
        setMixed(on: boolean) {
            mixed(on);
            if (on) group.value = null;
        },
    });
}
