// A switch: an option on or off (role=switch), shown as a small track. A mixed switch (a multiple
// selection that is partly on) shows a half track, says so in its name, and a click turns it on.
import './switch.css';
import { type Hooked, flag, hooked, make, setAttribute } from './dom';
import type { Pressed } from './button';

export type KitSwitch = HTMLButtonElement & { checked: Pressed };

export function switchControl(
    options: Hooked & { label: string; checked?: Pressed; onChange?: (on: boolean) => void },
): KitSwitch {
    const s = hooked(make('button', 'kit-switch'), options.test) as KitSwitch;
    s.type = 'button';
    s.setAttribute('role', 'switch');
    s.append(make('span', 'kit-switch__track'), make('span', 'kit-switch__label', options.label));
    let state: Pressed = false;
    // Configurable: a control built on this one (a section's Enabled switch) follows it too.
    Object.defineProperty(s, 'checked', {
        configurable: true,
        get: () => state,
        set: (value: Pressed) => {
            state = value;
            setAttribute(s, 'aria-checked', String(value === true));
            flag(s, 'mixed', value === 'mixed');
            setAttribute(
                s,
                'aria-label',
                value === 'mixed' ? `${options.label} (mixed)` : options.label,
            );
        },
    });
    s.checked = options.checked ?? false;
    s.addEventListener('click', () => {
        s.checked = state !== true;
        options.onChange?.(state === true);
    });
    return s;
}
