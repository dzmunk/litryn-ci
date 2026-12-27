// A choice from a list, as a kit dropdown (dropdown.ts) in a field: the label, then the value and
// its menu. The control is the dropdown's trigger, which holds the value as a select does; a null
// value is mixed. `setChoices` replaces the list when it differs.
import type { Hooked } from './dom';
import { type DropdownChoice, type KitChoice, dropdown } from './dropdown';
import { type KitField, fieldShell } from './field';

export type KitSelectField = KitField<KitChoice> & {
    /** Replaces the choices when they differ; true when they did. */
    setChoices(choices: readonly DropdownChoice[]): boolean;
    /** Shows the value in force muted while nothing is chosen: its choice's label, or as it is;
     * '' where it is not known, which shows the field's own placeholder. */
    setInForce(value: string): void;
    /** The choice made last was refused: the value before it is shown again. */
    back(): void;
};

export function selectField(
    options: Hooked & {
        label: string;
        choices: readonly DropdownChoice[];
        value?: string | null;
        /** Shown muted while nothing is chosen: the value in force. */
        placeholder?: string;
        onChange?: (value: string) => void;
    },
): KitSelectField {
    let choices = options.choices;
    const list = dropdown({
        label: options.label,
        choices: () => choices,
        placeholder: options.placeholder,
        value: options.value === undefined ? (choices[0]?.value ?? '') : options.value,
        onChange: (value) => {
            field.element.removeAttribute('data-mixed');
            options.onChange?.(value);
        },
    });
    const field = fieldShell(options.label, list.trigger, options.test);
    // The shell placed the trigger in its row: it goes back in front of its menu.
    list.prepend(list.trigger);
    list.classList.add('kit-field__choice');
    field.row.prepend(list);
    const mixed = field.setMixed;
    if (options.value === null) mixed(true);
    return Object.assign(field, {
        setMixed(on: boolean) {
            mixed(on);
            if (on) list.value = null;
        },
        setChoices(next: readonly DropdownChoice[]) {
            const key = (c: readonly DropdownChoice[]) =>
                JSON.stringify(c.map((x) => [x.value, x.label, !!x.disabled, x.reason ?? '']));
            if (key(next) === key(choices)) return false;
            choices = next;
            list.value = list.value;
            return true;
        },
        back() {
            list.back();
            mixed(list.value === null);
        },
        setInForce: (value: string) =>
            list.setPlaceholder(
                value
                    ? (choices.find((c) => c.value === value)?.label ?? value)
                    : (options.placeholder ?? ''),
            ),
    });
}
