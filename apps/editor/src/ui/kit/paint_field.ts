// A paint as a field (a text colour, a fill, a rule's paint): the well showing it, which opens the
// document's swatches and a hex entry, then the paint as written with a chevron that lists the
// swatches by name. The text stays editable, so a value's name or any paint the engine reads may
// be typed; it commits on Enter or leaving it, a swatch when chosen. Where the paint may be absent
// (`setNone`) the well and the list offer None first, written `none`.
import { readablePaint } from './readable_paint';
import paintFieldCss from './paint_field.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Swatch, colourWell } from './colour_well';
import './colour_well_in_force';
import { type Hooked, setAttribute } from './dom';
import { type KitTextField, textField } from './field';
import { menuButton } from './menu';
import { tooltip } from './tooltip';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(paintFieldCss);

/** No paint, as the document writes it. */
const NONE = 'none';
/** What the well and the list offer. */
type Offered = { swatches: Swatch[]; none: boolean };
/** A written paint as the well takes it: None for no paint. */
const wellValue = (value: string) => (value && value !== NONE ? value : null);

export type KitPaintField = KitTextField & {
    setSwatches(swatches: Swatch[]): void;
    /** The paint in force where the field is empty, shown muted and by the well; '' for none
     * known, which shows the field's own placeholder. */
    setInForce(paint: string): void;
    /** Whether None is a choice. */
    setNone(on: boolean): void;
};

/** The chevron's menu: None where it is a choice, then the swatches by name. */
function swatchList(label: string, { swatches, none }: Offered, choose: (name: string) => void) {
    const named = swatches.map((s) => ({ label: s.name, onSelect: () => choose(s.name) }));
    const menu = menuButton({
        label: `${label} swatches`,
        icon: 'chevDown',
        iconOnly: true,
        variant: 'quiet',
        items: none ? [{ label: 'None', onSelect: () => choose(NONE) }, ...named] : named,
    });
    menu.classList.add('kit-paint-field__list');
    return menu;
}

/** The field's states reach its well and its list; new swatches rebuild the list. */
function extended(
    field: KitTextField,
    well: ReturnType<typeof colourWell>,
    menu: () => ReturnType<typeof swatchList>,
    offer: (change: Partial<Offered>) => void,
): KitPaintField {
    const { setDisabled, setMixed } = field;
    const { placeholder } = field.control;
    let listed = '';
    let mixed = false;
    let none = false;
    return Object.assign(field, {
        setDisabled(why: string) {
            setDisabled(why);
            well.setDisabled(why);
            menu().trigger.setDisabled(why);
        },
        setMixed(on: boolean) {
            mixed = on;
            setMixed(on);
            well.setMixed(on);
        },
        setInForce(paint: string) {
            if (mixed) return;
            setAttribute(field.control, 'placeholder', readablePaint(paint) || placeholder);
            if (!field.value) well.setInForce(wellValue(paint));
        },
        setSwatches(next: Swatch[]) {
            const key = JSON.stringify(next);
            if (key === listed) return;
            listed = key;
            well.setSwatches(next);
            offer({ swatches: next });
        },
        setNone(on: boolean) {
            if (on === none) return;
            none = on;
            offer({ none });
        },
    });
}

/** The field's value, written, shows in the well too. */
function wellFollows(field: object, well: { value: string | null }) {
    const text = Object.getOwnPropertyDescriptor(field, 'value')!;
    Object.defineProperty(field, 'value', {
        get: text.get,
        set: (value: string) => {
            text.set!.call(field, readablePaint(value));
            well.value = wellValue(value);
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
    let offered: Offered = { swatches: [], none: false };
    // A hint ("#1e3c5a or a colour name") is longer than the field: it is the field's tooltip,
    // and the field stays empty, or muted with the paint in force, until a paint is written.
    const hint = options.placeholder?.includes(' ') ? options.placeholder : undefined;
    const field = textField({
        ...options,
        placeholder: hint ? undefined : options.placeholder,
        onCommit: (value) => {
            well.value = wellValue(value);
            options.onCommit?.(value);
        },
    });
    // A swatch chosen in the well or the list commits as typing it would.
    const choose = (name: string) => {
        // None where there is none already is no change, whether written or in force.
        const already = field.value || (name === NONE ? field.control.placeholder : '');
        if (name === already) return;
        field.value = name;
        options.onCommit?.(name);
    };
    const well = colourWell({
        label: options.label,
        kind: 'fill',
        none: () => offered.none,
        onChange: (value) => choose(value ?? NONE),
    });
    let menu = swatchList(options.label, offered, choose);
    // The well stands first but follows the text in the document, so the field's first input is
    // the paint as written, not the well's hex entry.
    well.classList.add('kit-paint-field__well');
    field.control.after(menu, well);
    field.element.classList.add('kit-paint-field');
    if (hint) tooltip(field.control, hint);
    wellFollows(field, well);
    return extended(
        field,
        well,
        () => menu,
        (change) => {
            offered = { ...offered, ...change };
            const fresh = swatchList(options.label, offered, choose);
            fresh.trigger.setDisabled(menu.trigger.dataset.why ?? '');
            menu.replaceWith(fresh);
            menu = fresh;
        },
    );
}
