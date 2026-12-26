// A colour well: a small button showing a paint (a fill, a stroke, text colour or a highlight)
// that opens the document's swatches, None where the paint may be absent, and a hex field. The
// value is what the document writes: a swatch's name or `#rrggbb`; null is None. Mixed (a
// selection whose paints differ) shows a split well and says so in its name.
import { writeDisabled } from './steady';
import './colour_well.css';
import { type Hooked, RETURN_KEYBOARD, flag, hooked, make, setAttribute, uid } from './dom';
import { placeMenu } from './dropdown';
import { nameFor, tooltip } from './tooltip';

/** A paint the document names: `name` as written, `colour` a CSS colour to show it. */
export type Swatch = { name: string; colour: string };
type WellKind = 'fill' | 'stroke' | 'text' | 'highlight';
type WellOptions = Hooked & {
    label: string;
    kind: WellKind;
    value?: string | null;
    swatches?: Swatch[];
    /** None is a choice: the paint may be absent; a function is asked as the well opens. */
    none?: boolean | (() => boolean);
    /** A choice made with the keys gives the keyboard back to the text too, as one made with the
     * mouse does: a toolbar's well (kit menu `returns`). */
    returnsKeyboard?: boolean;
    onChange?: (value: string | null) => void;
};
type KitColourWell = HTMLElement & {
    value: string | null;
    setSwatches(swatches: Swatch[]): void;
    /** The paint in force while none is written: shown muted (its part imports
     * `./colour_well_in_force`), and None is then a change. */
    setInForce(paint: string | null): void;
    setMixed(mixed: boolean): void;
    setDisabled(disabled: boolean): void;
    /** What the paint is for, said after it in the well's tooltip. */
    setUse(use: string): void;
};

const HEX = /^#[0-9a-f]{6}$/;

/** The CSS colour a value shows, or null for None or a name the swatches lack. */
const shown = (value: string | null, swatches: Swatch[]) =>
    value === null
        ? null
        : (swatches.find((s) => s.name === value)?.colour ?? (HEX.test(value) ? value : null));

function swatchButton(label: string, colour: string | null, value: string | null) {
    const b = make('button', 'kit-colour-well__swatch');
    b.type = 'button';
    b.tabIndex = -1;
    b.dataset.value = value ?? '';
    b.setAttribute('aria-label', label);
    if (colour) b.style.setProperty('--kit-paint', colour);
    else flag(b, 'none', true);
    tooltip(b, label);
    return b;
}

/** Arrows move among the swatches (one Tab stop); Enter or Space chooses as a click does. */
function gridKeys(grid: HTMLElement) {
    grid.addEventListener('keydown', (event) => {
        const step = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 }[event.key];
        if (!step) return;
        event.preventDefault();
        const all = [...grid.children] as HTMLButtonElement[];
        const at = all.indexOf(document.activeElement as HTMLButtonElement);
        const next = all[(at + step + all.length) % all.length];
        for (const b of all) b.tabIndex = b === next ? 0 : -1;
        next.focus();
    });
}

/** The popover's hex field: Enter chooses a typed colour, or says why it is not one; where it
 * gives the keyboard back to the text (`back`), the Enter is never typed there. */
function hexEntry(label: string, choose: (value: string, back: boolean) => void, back: boolean) {
    const input = make('input', 'kit-field__input kit-field__input--hex');
    input.spellcheck = false;
    input.maxLength = 7;
    input.placeholder = '#rrggbb';
    input.setAttribute('aria-label', `${label} (hex)`);
    const message = make('p', 'kit-field__message');
    message.id = uid('well-message');
    message.hidden = true;
    input.addEventListener('keydown', (event) => {
        if (event.key !== 'Enter') return;
        if (back) event.preventDefault();
        const value = input.value.trim().toLowerCase();
        const ok = HEX.test(value);
        message.textContent = ok ? '' : `Not a colour: ${value}`;
        message.hidden = ok;
        input.toggleAttribute('aria-invalid', !ok);
        if (ok) input.removeAttribute('aria-describedby');
        else input.setAttribute('aria-describedby', message.id);
        if (ok) choose(value, back);
    });
    return { input, message };
}

/** The popover: swatches (None first where allowed) and the hex field, one of them given the
 * keyboard as it opens; a choice that gives the keyboard back to the text (`back`) is one made with
 * the mouse, or with the keys too in a well that `returnsKeyboard`. */
function popover(options: WellOptions, choose: (value: string | null, back?: boolean) => void) {
    const pop = make('div', 'kit-colour-well__pop');
    pop.setAttribute('role', 'dialog');
    pop.setAttribute('aria-label', options.label);
    pop.hidden = true;
    pop.id = uid('well');
    const grid = make('div', 'kit-colour-well__grid');
    grid.setAttribute('role', 'group');
    grid.setAttribute('aria-label', 'Swatches');
    grid.addEventListener('click', (event) => {
        const b = (event.target as HTMLElement).closest<HTMLButtonElement>('button');
        // A swatch clicked, as a menu's entry, gives the keyboard back (a dialog keeps it).
        const back = (event.detail > 0 || !!options.returnsKeyboard) && !grid.closest('dialog');
        if (b) choose(b.hasAttribute('data-none') ? null : b.dataset.value!, back);
    });
    gridKeys(grid);
    const hex = hexEntry(options.label, choose, !!options.returnsKeyboard);
    pop.append(grid, hex.input, hex.message);
    // Without a value, as for a paint in force, no swatch is the chosen one.
    const open = (swatches: Swatch[], value: string | null | undefined) => {
        const offered = typeof options.none === 'function' ? options.none() : options.none;
        const none = offered ? [swatchButton('None', null, null)] : [];
        const named = swatches.map((s) => swatchButton(s.name, s.colour, s.name));
        grid.replaceChildren(...none, ...named);
        const all = [...grid.children] as HTMLButtonElement[];
        const valueOf = (b: HTMLButtonElement) =>
            b.hasAttribute('data-none') ? null : b.dataset.value;
        const current = all.find((b) => valueOf(b) === value);
        for (const b of all) b.setAttribute('aria-pressed', String(b === current));
        const stop = current ?? all[0];
        if (stop) stop.tabIndex = 0;
        hex.input.value = value && HEX.test(value) ? value : '';
        (stop ?? hex.input).focus({ preventScroll: true });
    };
    return { pop, open };
}

/** Opens and closes the popover under the well: a click outside or Escape closes it. It opens over
 * the page against the well, as a dropdown's menu does (placeMenu), so a toolbar row that clips
 * its controls neither clips it nor scrolls to show it, and it follows the well while open. */
function anchored(root: HTMLElement, well: HTMLButtonElement, pop: HTMLElement, first: () => void) {
    const place = () => placeMenu(pop, well);
    const scrolled = (event: Event) => !pop.contains(event.target as Node) && place();
    const close = (restore: boolean) => {
        if (pop.hidden) return;
        pop.hidden = true;
        well.setAttribute('aria-expanded', 'false');
        document.removeEventListener('pointerdown', outside, true);
        document.removeEventListener('scroll', scrolled, true);
        removeEventListener('resize', place);
        if (restore) well.focus();
    };
    const outside = (event: Event) => !root.contains(event.target as Node) && close(false);
    const open = () => {
        pop.hidden = false;
        well.setAttribute('aria-expanded', 'true');
        place();
        document.addEventListener('pointerdown', outside, true);
        document.addEventListener('scroll', scrolled, true);
        addEventListener('resize', place);
        first();
    };
    well.addEventListener('click', () => (pop.hidden ? open() : close(true)));
    pop.addEventListener('keydown', (event) => {
        if (event.key !== 'Escape') return;
        event.stopPropagation();
        close(true);
    });
    return close;
}

function wellButton(label: string, kind: WellKind) {
    const well = make('button', 'kit-colour-well__button');
    well.type = 'button';
    well.setAttribute('aria-haspopup', 'dialog');
    well.setAttribute('aria-expanded', 'false');
    // Text colour and a highlight show a letter: over a bar of the paint, or on it.
    const letter = kind === 'text' || kind === 'highlight' ? 'A' : undefined;
    well.append(make('span', 'kit-colour-well__paint', letter));
    tooltip(well, label);
    return well;
}

/** What a well shows: its value, the paint in force while there is none, or that the paints differ;
 * the swatches it names them by, and what the paint is for. */
interface Shown {
    value: string | null;
    inForce: string | null;
    mixed: boolean;
    swatches: Swatch[];
    use: string;
}

/** Shows the paint, its CSS colour or the mark of None, and names it on the well. */
function showPaint(
    root: HTMLElement,
    well: HTMLButtonElement,
    label: string,
    { value, inForce, mixed, swatches, use }: Shown,
) {
    const paint = value ?? inForce,
        colour = shown(paint, swatches);
    // Written only when it changes: Chrome restyles and repaints for a same-value write.
    if (root.style.getPropertyValue('--kit-paint') !== (colour ?? ''))
        if (colour) root.style.setProperty('--kit-paint', colour);
        else root.style.removeProperty('--kit-paint');
    flag(root, 'none', !mixed && !colour);
    flag(root, 'mixed', mixed);
    flag(root, 'in-force', !mixed && value === null && inForce !== null);
    const said = `${label}: ${mixed ? 'Mixed' : (paint ?? 'None')}`;
    setAttribute(well, 'aria-label', said);
    setAttribute(well, 'data-tooltip', nameFor(said, use));
}

export function colourWell(options: WellOptions): KitColourWell {
    const root = hooked(make('div', 'kit-colour-well'), options.test);
    root.dataset.kind = options.kind;
    const well = wellButton(options.label, options.kind);
    const held: Shown = {
        value: options.value ?? null,
        inForce: null,
        mixed: false,
        swatches: options.swatches ?? [],
        use: '',
    };
    const show = (next: Partial<Shown> = {}) =>
        showPaint(root, well, options.label, Object.assign(held, next));
    const set = (value: string | null) => show({ value, inForce: null, mixed: false });
    const { pop, open } = popover(options, (next, back = false) => {
        close(!back);
        const changed = held.mixed || next !== held.value || held.inForce !== null;
        set(next);
        if (back) root.dispatchEvent(new Event(RETURN_KEYBOARD, { bubbles: true }));
        if (changed) options.onChange?.(next);
    });
    well.setAttribute('aria-controls', pop.id);
    const close = anchored(root, well, pop, () => {
        const { value, inForce, mixed, swatches } = held;
        open(swatches, mixed ? null : inForce === null ? value : undefined);
    });
    root.append(well, pop);
    show();
    const api = {
        setSwatches: (swatches: Swatch[]) => show({ swatches }),
        setInForce: (paint: string | null) => show({ inForce: held.value === null ? paint : null }),
        setMixed: (mixed: boolean) => show({ mixed }),
        setUse: (use: string) => show({ use }),
        setDisabled(disabled: boolean) {
            if (disabled) close(false);
            writeDisabled(well, disabled);
            flag(root, 'disabled', disabled);
        },
    };
    return Object.defineProperty(Object.assign(root, api), 'value', {
        get: () => (held.mixed ? null : held.value),
        set,
    }) as unknown as KitColourWell;
}
