// A length or number field. What is typed is written as Litryn spells it (quantity_entry.ts:
// `12pt+2` is `14pt`, `*1.5` scales the value, a typed unit stays); Arrow Up and Down step the
// last term by `step` (Shift: ten steps), and so does one notch of the mouse wheel over the
// focused field (one step per notch). With `onPreview`, a step only previews and Enter or leaving
// the field commits once; without it each step commits. Escape restores the committed value and
// ends a preview. A field with no value written here shows the value in force as its placeholder.
import { type Hooked, flag, make } from './dom';
import { type KitField, fieldShell } from './field';
import { parseQuantity, stepQuantity } from './quantity';
import { evaluateEntry } from './quantity_entry';

type NumberOptions = Hooked & {
    label: string;
    value?: string;
    /** The unit an entry without one is in; shown after the field. */
    unit?: string;
    /** Units an entry may name. */
    units?: readonly string[];
    step?: number;
    onCommit?: (value: string) => void;
    /** A transient value while stepping, scrubbing or wheeling; null ends the preview. */
    onPreview?: (value: string | null) => void;
};
export type KitNumberField = KitField<HTMLInputElement> & {
    value: string;
    /** Shows a transient value (a drag in progress), reported through onPreview. */
    preview(value: string): void;
    /** Restores the committed value and ends a preview. */
    cancel(): void;
    /** No value written here: the field is empty and shows the value in force, from `source`. */
    showInherited(value: string, source: string): void;
};

/** Pixels of wheel travel per step when the wheel reports pixels (a notch is about 50 to 120). */
const WHEEL_PIXELS = 40;

function numberInput(options: NumberOptions) {
    const input = make('input', 'kit-field__input kit-field__input--number');
    input.inputMode = 'decimal';
    input.autocomplete = 'off';
    input.spellcheck = false;
    input.value = options.value ?? '';
    return input;
}

/** One step per notch: a line or page notch is one step, pixels accumulate to one. */
function wheelSteps(input: HTMLInputElement, step: (direction: number) => void) {
    let travel = 0;
    input.addEventListener(
        'wheel',
        (event) => {
            // Only the focused field takes the wheel, so the panel still scrolls past others;
            // Ctrl or Command with the wheel stays the canvas zoom.
            if (document.activeElement !== input || input.disabled) return;
            if (event.ctrlKey || event.metaKey) return;
            event.preventDefault();
            if (event.deltaMode !== WheelEvent.DOM_DELTA_PIXEL) travel = 0;
            else if (Math.abs((travel += event.deltaY)) < WHEEL_PIXELS) return;
            const delta = event.deltaMode === WheelEvent.DOM_DELTA_PIXEL ? travel : event.deltaY;
            travel = 0;
            if (delta) step(delta < 0 ? 1 : -1);
        },
        { passive: false },
    );
}

function keys(input: HTMLInputElement, state: State, step: number) {
    input.addEventListener('keydown', (event) => {
        if (event.key === 'Enter') state.commit();
        else if (event.key === 'Escape' && state.changed()) {
            event.stopPropagation();
            state.cancel();
        } else if (event.key === 'ArrowUp' || event.key === 'ArrowDown') {
            if (parseQuantity(input.value || '0', state.units) === null) return;
            event.preventDefault();
            const n = (event.shiftKey ? 10 : 1) * (event.key === 'ArrowUp' ? 1 : -1);
            state.stepBy(n * step);
        }
    });
}

type State = ReturnType<typeof fieldState>;

/** The field's committed value and its preview: commit, cancel, preview and step. */
function fieldState(
    input: HTMLInputElement,
    field: KitField<HTMLInputElement>,
    options: NumberOptions,
) {
    const units = options.units ?? (options.unit ? [options.unit] : []);
    let committed = input.value;
    let previewing = false;
    const endPreview = () => {
        if (previewing) options.onPreview?.(null);
        previewing = false;
    };
    const state = {
        units,
        committed: () => committed,
        changed: () => previewing || input.value !== committed,
        set(value: string, inherited: boolean) {
            committed = input.value = value;
            flag(field.element, 'inherited', inherited);
            if (!inherited) input.title = '';
            field.setError(null);
            endPreview();
        },
        commit() {
            const entry = input.value.trim();
            const spelled = entry ? evaluateEntry(entry, committed, units, options.unit) : '';
            if (spelled === null) {
                field.setError(`Not a ${units.length ? 'length' : 'number'}: ${entry}`);
                return;
            }
            const changed = spelled !== committed;
            state.set(spelled, false);
            if (changed) options.onCommit?.(spelled);
        },
        cancel() {
            input.value = committed;
            field.setError(null);
            endPreview();
        },
        preview(value: string) {
            input.value = value;
            previewing = true;
            options.onPreview?.(value);
        },
        stepBy(delta: number) {
            const spelled = parseQuantity(input.value || input.placeholder || '0', units);
            if (spelled === null) return;
            state.preview(stepQuantity(spelled, delta));
            if (!options.onPreview) state.commit();
        },
    };
    return state;
}

export function numberField(options: NumberOptions): KitNumberField {
    const input = numberInput(options);
    const unit = options.unit ? make('span', 'kit-field__unit', options.unit) : null;
    unit?.setAttribute('aria-hidden', 'true');
    const field = fieldShell(options.label, input, options.test, unit ? [unit] : []);
    if (options.unit) input.setAttribute('aria-label', `${options.label} (${options.unit})`);
    const state = fieldState(input, field, options);
    input.addEventListener('change', () => state.commit());
    // A preview the person leaves is committed, as Enter would.
    input.addEventListener('blur', () => state.changed() && state.commit());
    keys(input, state, options.step ?? 1);
    wheelSteps(input, (direction) => state.stepBy(direction * (options.step ?? 1)));
    const extended = Object.assign(field, {
        preview: state.preview,
        cancel: state.cancel,
        showInherited(value: string, source: string) {
            state.set('', true);
            input.placeholder = value;
            input.title = `From ${source}`;
        },
    });
    // Configurable: a field built on this one (slider_number.ts) shows a set value too.
    return Object.defineProperty(extended, 'value', {
        configurable: true,
        get: state.committed,
        set: (value: string) => state.set(value, false),
    }) as KitNumberField;
}
