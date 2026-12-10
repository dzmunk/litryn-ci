// A paint as a field (a text colour, a fill, a rule's paint): the well showing it, which opens the
// document's swatches and a hex entry, then the paint as written with a chevron that lists the
// swatches by name. The text stays editable, so a value's name or any paint the engine reads may
// be typed; it commits on Enter or leaving it, a swatch when chosen.
import paintFieldCss from './paint_field.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Swatch, colourWell } from './colour_well';
import type { Hooked } from './dom';
import { type KitTextField, textField } from './field';
import { menuButton } from './menu';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(paintFieldCss);

export type KitPaintField = KitTextField & { setSwatches(swatches: Swatch[]): void };

/** The chevron's menu: the swatches by name. */
function swatchList(label: string, swatches: Swatch[], choose: (name: string) => void) {
    const menu = menuButton({
        label: `${label} swatches`,
        icon: 'chevDown',
        iconOnly: true,
        variant: 'quiet',
        items: swatches.map((s) => ({ label: s.name, onSelect: () => choose(s.name) })),
    });
    menu.classList.add('kit-paint-field__list');
    return menu;
}

/** The field's states reach its well and its list; new swatches rebuild the list. */
function extended(
    field: KitTextField,
    well: ReturnType<typeof colourWell>,
    menu: () => ReturnType<typeof swatchList>,
    relist: (swatches: Swatch[]) => void,
): KitPaintField {
    const { setDisabled, setMixed } = field;
    let listed = '';
    return Object.assign(field, {
        setDisabled(on: boolean) {
            setDisabled(on);
            well.setDisabled(on);
            menu().trigger.disabled = on;
        },
        setMixed(on: boolean) {
            setMixed(on);
            well.setMixed(on);
        },
        setSwatches(next: Swatch[]) {
            const key = JSON.stringify(next);
            if (key === listed) return;
            listed = key;
            well.setSwatches(next);
            relist(next);
        },
    });
}

export function paintField(
    options: Hooked & {
        label: string;
        placeholder?: string;
        onCommit?: (value: string) => void;
    },
): KitPaintField {
    let swatches: Swatch[] = [];
    const field = textField({
        ...options,
        onCommit: (value) => {
            well.value = value || null;
            options.onCommit?.(value);
        },
    });
    // A swatch chosen in the well or the list commits as typing it would.
    const choose = (name: string) => {
        if (name === field.value) return;
        field.value = name;
        options.onCommit?.(name);
    };
    const well = colourWell({
        label: options.label,
        kind: 'fill',
        onChange: (value) => value !== null && choose(value),
    });
    let menu = swatchList(options.label, swatches, choose);
    // The well stands first but follows the text in the document, so the field's first input is
    // the paint as written, not the well's hex entry.
    well.classList.add('kit-paint-field__well');
    field.control.after(menu, well);
    field.element.classList.add('kit-paint-field');
    const text = Object.getOwnPropertyDescriptor(field, 'value')!;
    Object.defineProperty(field, 'value', {
        get: text.get,
        set: (value: string) => {
            text.set!.call(field, value);
            well.value = value || null;
        },
    });
    return extended(
        field,
        well,
        () => menu,
        (next) => {
            swatches = next;
            const fresh = swatchList(options.label, swatches, choose);
            fresh.trigger.disabled = menu.trigger.disabled;
            menu.replaceWith(fresh);
            menu = fresh;
        },
    );
}
