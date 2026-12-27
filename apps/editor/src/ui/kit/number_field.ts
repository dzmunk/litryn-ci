// A length or number field. What is typed is written as Litryn spells it (quantity_entry.ts:
// `12pt+2` is `14pt`, `*1.5` scales the value, a typed unit stays); Arrow Up and Down step the
// last term by `step` (Shift: ten steps), and so does one notch of the mouse wheel over the
// focused field (one step per notch). With `onPreview`, a step only previews and Enter or leaving
// the field commits once; without it each step commits. Escape restores the committed value and
// ends a preview. A field with no value written here shows the value in force as its placeholder.
// The input, its unit and its steppers (▲ ▼, a step each) stand in one box; a compact field (a
// toolbar's) hides its label, which stays its accessible name and tooltip, and may lead with an
// icon.
import { type Hooked, flag, make, setAttribute, setValue } from './dom';
import { prependIcon } from './icons';
import { nameFor, tooltip } from './tooltip';
import { type KitField, fieldShell, typedOver } from './field';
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
    /** Whole-number limits for the steppers. The owning command still checks typed entries. */
    count?: { min: number; max?: number };
    onCommit?: (value: string) => void;
    /** A transient value while stepping, scrubbing or wheeling; null ends the preview. */
    onPreview?: (value: string | null) => void;
    /** No label shown, an icon leading the box instead (a toolbar's field). */
    compact?: boolean;
    icon?: string;
    /** Shown while the field is empty: the value in force. */
    placeholder?: string;
    /** The value is a length in `unit`: a bare number is reported with the unit's name, and a
     * value set in the unit shows without it (the unit stands after the box). */
    namesUnit?: boolean;
    /** Where a value shows its own unit: the unit a bare number typed is in, by the value the field
     * shows (its own, else the one in force). */
    bareUnit?: (shown: string) => string;
    /** An entry that is no quantity (an expression naming a value) is reported as typed, for the
     * engine to read, rather than refused here. */
    anyEntry?: boolean;
};
export type KitNumberField = KitField<HTMLInputElement> & {
    value: string;
    /** Shows a transient value (a drag in progress), reported through onPreview. */
    preview(value: string): void;
    /** Restores the committed value and ends a preview. */
    cancel(): void;
    /** The value reported last was refused: the one before it is shown again. */
    back(): void;
    /** No value written here: the field is empty and shows the value in force, from `source`. */
    showInherited(value: string, source: string): void;
    /** What its value is for, said after its name in a compact field's tooltip. */
    setUse(use: string): void;
};

const NUMBER = /^[+-]?(\d+(\.\d*)?|\.\d+)$/;
/** A number without a unit, or a share of one. */
const BARE = /^([+-]?(?:\d+(?:\.\d*)?|\.\d+))( \/ [\d.]+)?$/;

/** An entry as reported: a bare number in a field that names its unit takes the unit's name. */
const named = (spelled: string, options: NumberOptions) =>
    options.namesUnit && options.unit && NUMBER.test(spelled) ? spelled + options.unit : spelled;

/** A value as shown: in a field that names its unit, a number in that unit without its name. */
function bare(value: string, options: NumberOptions) {
    const unit = options.namesUnit ? options.unit : undefined;
    if (!unit || !value.endsWith(unit)) return value;
    const number = value.slice(0, -unit.length);
    return NUMBER.test(number) ? number : value;
}

/** Pixels of wheel travel per step when the wheel reports pixels (a notch is about 50 to 120). */
const WHEEL_PIXELS = 40;

function numberInput(options: NumberOptions) {
    const input = make('input', 'kit-field__input kit-field__input--number');
    input.inputMode = 'decimal';
    input.autocomplete = 'off';
    input.spellcheck = false;
    input.value = options.value ?? '';
    input.placeholder = options.placeholder ?? '';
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

/** The value committed last and how it is shown, for the field to go back to. */
const asShown = (input: HTMLInputElement, field: KitField<HTMLInputElement>, value: string) => ({
    value,
    inherited: 'inherited' in field.element.dataset,
    title: input.title,
});

/** Start at the value shown. A hint such as “0 for no limit” is not a count. */
function nextStep(
    input: HTMLInputElement,
    units: readonly string[],
    delta: number,
    count: NumberOptions['count'],
) {
    if (input.disabled) return null;
    const spelled = parseQuantity(input.value || input.placeholder || '0', units);
    if (!count) return spelled === null ? null : stepQuantity(spelled, delta);
    if (input.value && !spelled) return null;
    if (spelled && !/^\d+$/.test(spelled)) return null;
    const value = Number(spelled ?? '0');
    if (!Number.isSafeInteger(value)) return null;
    const next = Math.max(count.min, Math.min(count.max ?? Number.MAX_SAFE_INTEGER, value + delta));
    return input.value && next === value ? null : String(next);
}

/** What is typed as the field takes it: a quantity spelled out, a bare number with its unit;
 * anything where the field takes any entry, else null, and why. */
function entered(
    input: HTMLInputElement,
    committed: string,
    units: readonly string[],
    options: NumberOptions,
) {
    const entry = input.value.trim();
    const shown = committed || input.placeholder;
    const evaluated = entry ? evaluateEntry(entry, committed, units, options.unit) : '';
    if (evaluated && options.bareUnit && BARE.test(evaluated))
        return { spelled: evaluated.replace(BARE, `$1${options.bareUnit(shown)}$2`), why: '' };
    const spelled = evaluated === null && options.anyEntry ? entry : evaluated;
    return { spelled, why: `Not a ${units.length ? 'length' : 'number'}: ${entry}` };
}

/** The field's committed value and its preview: commit, cancel, preview and step. An entry that is
 * no quantity is refused: the message says so, and the value in force is shown again. A value
 * `read` leaves what the person is typing as it is (`typedOver`). */
function fieldState(
    input: HTMLInputElement,
    field: KitField<HTMLInputElement>,
    options: NumberOptions,
) {
    const units = options.units ?? (options.unit ? [options.unit] : []);
    let committed = input.value;
    let before = asShown(input, field, committed);
    let previewing = false;
    const endPreview = () => {
        if (previewing) options.onPreview?.(null);
        previewing = false;
    };
    const state = {
        units,
        committed: () => committed,
        changed: () => previewing || input.value !== committed || 'error' in field.element.dataset,
        set(value: string, inherited: boolean, read = true) {
            if (read && typedOver(input, committed)) return void (committed = value);
            committed = value;
            setValue(input, value);
            flag(field.element, 'inherited', inherited);
            if (!inherited) setAttribute(input, 'title', '');
            field.setError(null);
            endPreview();
        },
        commit() {
            // Nothing typed since, as when leaving the field follows Enter: a refusal stays said.
            if (!previewing && input.value === committed) return;
            const { spelled, why } = entered(input, committed, units, options);
            if (spelled === null) return state.cancel(why);
            const display = bare(spelled, options);
            const changed = display !== committed;
            if (changed) before = asShown(input, field, committed);
            state.set(display, false, false);
            if (changed) options.onCommit?.(named(spelled, options));
        },
        cancel(why: string | null = null) {
            input.value = committed;
            field.setError(why);
            endPreview();
        },
        back() {
            state.set(before.value, before.inherited);
            setAttribute(input, 'title', before.title);
        },
        preview(value: string) {
            input.value = value;
            previewing = true;
            options.onPreview?.(value);
        },
        stepBy(delta: number) {
            const next = nextStep(input, units, delta, options.count);
            if (next === null) return;
            state.preview(next);
            if (!options.onPreview) state.commit();
        },
    };
    return state;
}

/** ▲ and ▼: a step up or down each; the keyboard stays in the field. */
function steppers(state: State, step: number) {
    const column = make('span', 'kit-field__steppers');
    column.setAttribute('aria-hidden', 'true');
    for (const [glyph, direction] of [
        ['▲', 1],
        ['▼', -1],
    ] as const) {
        const b = make('button', 'kit-field__stepper', glyph);
        b.type = 'button';
        b.tabIndex = -1;
        b.addEventListener('pointerdown', (event) => event.preventDefault());
        b.addEventListener('click', () => state.stepBy(direction * step));
        column.append(b);
    }
    return column;
}

export function numberField(options: NumberOptions): KitNumberField {
    const input = numberInput(options);
    const unit = options.unit ? make('span', 'kit-field__unit', options.unit) : null;
    unit?.setAttribute('aria-hidden', 'true');
    const field = fieldShell(options.label, input, options.test);
    if (options.unit) input.setAttribute('aria-label', `${options.label} (${options.unit})`);
    const state = fieldState(input, field, options);
    const box = make('span', 'kit-field__box');
    if (options.icon) {
        const lead = make('span', 'kit-field__lead');
        prependIcon(lead, options.icon);
        box.append(lead);
    }
    box.append(input, ...(unit ? [unit] : []), steppers(state, options.step ?? 1));
    field.row.prepend(box);
    if (options.compact) {
        field.element.classList.add('kit-field--compact');
        tooltip(field.element, options.label);
    }
    input.addEventListener('change', () => state.commit());
    // A preview the person leaves is committed, as Enter would.
    input.addEventListener('blur', () => state.changed() && state.commit());
    keys(input, state, options.step ?? 1);
    wheelSteps(input, (direction) => state.stepBy(direction * (options.step ?? 1)));
    const setMixed = field.setMixed;
    const extended = Object.assign(field, {
        // Mixed, nothing is committed: leaving the field writes nothing.
        setMixed(mixed: boolean) {
            if (mixed) state.set('', false);
            setMixed(mixed);
        },
        preview: state.preview,
        cancel: () => state.cancel(),
        back: state.back,
        setUse: (use: string) =>
            setAttribute(field.element, 'data-tooltip', nameFor(options.label, use)),
        showInherited(value: string, source: string) {
            state.set('', true);
            setAttribute(input, 'placeholder', value);
            setAttribute(input, 'title', `From ${source}`);
        },
    });
    // Configurable: a field built on this one (slider_number.ts) shows a set value too.
    return Object.defineProperty(extended, 'value', {
        configurable: true,
        get: state.committed,
        set: (value: string) => state.set(bare(value, options), false),
    }) as KitNumberField;
}
