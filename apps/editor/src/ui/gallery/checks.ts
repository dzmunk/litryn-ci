// The gallery's checkboxes: on, mixed and disabled.
import * as kit from '../kit';
import { type Say, group } from './frame';

export function checksGroup(say: Say) {
    return group(
        'Checkboxes',
        kit.checkbox({
            label: 'Hyphenate',
            checked: true,
            test: 'kit.checkbox',
            onChange: (c) => say(`checkbox: ${c}`),
        }),
        kit.checkbox({
            label: 'Keep with next',
            checked: 'mixed',
            test: 'kit.checkbox-mixed',
            onChange: (c) => say(`checkbox-mixed: ${c}`),
        }),
        (() => {
            const c = kit.checkbox({ label: 'Overprint', test: 'kit.checkbox-disabled' });
            c.input.disabled = true;
            return c;
        })(),
    );
}
