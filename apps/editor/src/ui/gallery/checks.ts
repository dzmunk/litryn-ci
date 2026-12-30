// The gallery's checkboxes: on, mixed and disabled.
import * as kit from '../kit';
import { bar } from '../kit/barred';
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
            bar(c.input, 'Only a fill or a stroke overprints.', c);
            return c;
        })(),
    );
}
