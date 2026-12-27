// A slider number: a number field with a slider beside it between two named ends. The slider
// covers 0 to `max` on a square-root scale, so its low end is as fine as its high end is coarse;
// a value past `max` stands at the high end and the field keeps it exactly. Dragging shows the
// value in the field as a preview, releasing commits it once; the field itself keeps the number field's typing,
// stepping and refusals.
import sliderNumberCss from './slider_number.css?text';
import { adoptSheet } from './adopt_sheet';
import { focusSafeDisable, make, setAttribute, setValue } from './dom';
import { type KitNumberField, numberField } from './number_field';
import { writeDisabled } from './steady';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(sliderNumberCss);

type SliderOptions = Parameters<typeof numberField>[0] & {
    /** The slider's high end, a whole number; positions run 0 to 100. */
    max: number;
    /** What the low and the high end mean, shown under the slider. */
    low: string;
    high: string;
};

const POSITIONS = 100;

/** The slider and its two ways between a position and a value. */
function rangeInput(options: SliderOptions) {
    const slider = make('input', 'kit-slider-number__slider');
    slider.type = 'range';
    slider.min = '0';
    slider.max = String(POSITIONS);
    slider.step = '1';
    slider.setAttribute('aria-label', `${options.label}: ${options.low} to ${options.high}`);
    const toValue = (position: number) =>
        String(Math.round((position * position * options.max) / (POSITIONS * POSITIONS)));
    const show = (value: string) => {
        const n = Number(value);
        const position =
            !value.trim() || !Number.isFinite(n) || n <= 0
                ? 0
                : Math.min(POSITIONS, Math.round(POSITIONS * Math.sqrt(n / options.max)));
        setValue(slider, String(position));
        setAttribute(slider, 'aria-valuetext', value);
    };
    return { slider, toValue, show };
}

/** The field's states and its set value reach the slider too. */
function follow(field: KitNumberField, slider: HTMLInputElement, show: (v: string) => void) {
    const { setDisabled, setLoading, setMixed } = field;
    const value = Object.getOwnPropertyDescriptor(field, 'value')!;
    const disableSlider = focusSafeDisable(slider, (disabled) => writeDisabled(slider, disabled));
    Object.assign(field, {
        setDisabled(disabled: boolean) {
            setDisabled(disabled);
            disableSlider(disabled);
        },
        setLoading(loading: boolean) {
            setLoading(loading);
            writeDisabled(slider, loading);
        },
        setMixed(mixed: boolean) {
            setMixed(mixed);
            if (mixed) setValue(slider, '0');
        },
    });
    return Object.defineProperty(field, 'value', {
        get: () => value.get!(),
        set: (v: string) => {
            value.set!(v);
            show(v);
        },
    }) as KitNumberField;
}

export function sliderNumber(options: SliderOptions): KitNumberField {
    const { slider, toValue, show } = rangeInput(options);
    const field = numberField({
        ...options,
        onCommit: (value) => {
            show(value);
            options.onCommit?.(value);
        },
    });
    field.element.classList.add('kit-slider-number');
    // The number's box keeps its width; the slider takes the rest of the row.
    field.control.parentElement!.classList.add('kit-slider-number__number');
    const ends = make('div', 'kit-slider-number__ends');
    ends.append(make('span', '', options.low), make('span', '', options.high));
    ends.setAttribute('aria-hidden', 'true');
    field.row.append(slider);
    field.row.after(ends);
    show(field.value);
    slider.addEventListener('input', () => {
        field.preview(toValue(Number(slider.value)));
        slider.setAttribute('aria-valuetext', field.control.value);
    });
    slider.addEventListener('change', () => field.control.dispatchEvent(new Event('change')));
    return follow(field, slider, show);
}
