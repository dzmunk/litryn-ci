// Buttons: a plain button with an optional icon, and a toggle button that stays pressed.
import { bar } from './barred';
import './button.css';
import { type Hooked, hooked, make, setBusy } from './dom';
import { prependIcon } from './icons';
import { tooltip } from './tooltip';

export type ButtonOptions = Hooked & {
    label: string;
    icon?: string;
    /** Only the icon shows; the label is the accessible name and the tooltip. */
    iconOnly?: boolean;
    variant?: 'default' | 'primary' | 'quiet';
    title?: string;
    /** Why it cannot be used now (barred.ts); '' where it can. */
    disabled?: string;
    onClick?: (event: MouseEvent) => void;
};
export type KitButton = HTMLButtonElement & {
    setDisabled(why: string): void;
    setLoading(loading: boolean): void;
};

export function button(options: ButtonOptions): KitButton {
    const variant = options.variant ?? 'default';
    const b = hooked(
        make('button', variant === 'default' ? 'kit-button' : `kit-button kit-button--${variant}`),
        options.test,
    );
    b.type = 'button';
    if (options.icon) prependIcon(b, options.icon);
    if (options.iconOnly) {
        b.classList.add('kit-button--icon-only');
        b.setAttribute('aria-label', options.label);
        tooltip(b, options.title ?? options.label);
    } else {
        b.append(make('span', 'kit-button__label', options.label));
        if (options.title) tooltip(b, options.title);
    }
    bar(b, options.disabled ?? '');
    if (options.onClick) b.addEventListener('click', options.onClick);
    return Object.assign(b, {
        setDisabled: (why: string) => bar(b, why),
        // A running action: inert and announced busy until it ends.
        setLoading(loading: boolean) {
            setBusy(b, loading);
            b.disabled = loading || b.hasAttribute('data-why');
        },
    });
}

export type Pressed = boolean | 'mixed';
type KitToggle = KitButton & { pressed: Pressed };

/** A button that stays pressed: aria-pressed true, false or mixed. */
export function toggleButton(
    options: ButtonOptions & { pressed?: Pressed; onToggle?: (pressed: boolean) => void },
): KitToggle {
    const b = button({ ...options, onClick: undefined }) as KitToggle;
    b.classList.add('kit-button--toggle');
    let state: Pressed = options.pressed ?? false;
    Object.defineProperty(b, 'pressed', {
        get: () => state,
        set: (value: Pressed) => {
            state = value;
            b.setAttribute('aria-pressed', String(value));
        },
    });
    b.pressed = state;
    b.addEventListener('click', () => {
        b.pressed = state !== true;
        options.onToggle?.(state === true);
    });
    return b;
}
