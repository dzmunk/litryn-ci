// A colour, by picker or as #rrggbb text; both stay in step.
import fieldColourCss from './field.colour.css?text';
import { adoptSheet } from './adopt_sheet';
import { writeDisabled } from './steady';
import { type Hooked, make, setAttribute, setValue } from './dom';
import { type KitField, fieldShell } from './field';

// Only lazily loaded parts use this, so the shell's style.css does not carry its picker's sheet.
adoptSheet(fieldColourCss);

type ColourOptions = Hooked & { label: string; value?: string; onChange?: (value: string) => void };

function colourControls(label: string) {
    const swatch = make('input', 'kit-field__swatch');
    swatch.type = 'color';
    const text = make('input', 'kit-field__input kit-field__input--hex');
    text.spellcheck = false;
    text.maxLength = 7;
    text.setAttribute('aria-label', `${label} (hex)`);
    return { swatch, text };
}

// Mixed and disabled reach the hex text as well as the swatch.
function extendStates(field: KitField<HTMLInputElement>, text: HTMLInputElement) {
    const setMixed = field.setMixed;
    field.setMixed = (mixed) => {
        setMixed(mixed);
        if (mixed) setValue(field.control, '');
        setValue(text, mixed ? '' : field.control.value);
        setAttribute(text, 'placeholder', mixed ? 'Mixed' : '');
    };
    const setDisabled = field.setDisabled;
    field.setDisabled = (disabled) => {
        setDisabled(disabled);
        writeDisabled(text, disabled);
    };
}

export function colourField(options: ColourOptions): KitField<HTMLInputElement> {
    const { swatch, text } = colourControls(options.label);
    const field = fieldShell(options.label, swatch, options.test, [text]);
    const set = (value: string) => {
        swatch.value = value;
        text.value = value;
    };
    set(options.value ?? '#000000');
    swatch.addEventListener('input', () => {
        text.value = swatch.value;
        field.setError(null);
    });
    let committed = swatch.value;
    const report = (value: string) => {
        if (value === committed) return;
        committed = value;
        options.onChange?.(value);
    };
    swatch.addEventListener('change', () => report(swatch.value));
    // Typed hex is committed on Enter or on leaving the field, as other fields are.
    const commit = () => {
        const value = text.value.trim().toLowerCase();
        if (!/^#[0-9a-f]{6}$/.test(value)) {
            field.setError(`Not a colour: ${value}`);
            return;
        }
        field.setError(null);
        set(value);
        report(value);
    };
    text.addEventListener('change', commit);
    text.addEventListener('keydown', (event) => {
        if (event.key === 'Enter') commit();
    });
    extendStates(field, text);
    return field;
}
