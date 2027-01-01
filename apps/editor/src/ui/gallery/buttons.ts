// The gallery's buttons, toggles and segmented controls in their states.
import * as kit from '../kit';
import { type Say, group } from './frame';

export const alignments: kit.Choice[] = [
    { value: 'start', label: 'Start' },
    { value: 'center', label: 'Centre' },
    { value: 'end', label: 'End' },
    { value: 'justify', label: 'Justify' },
];

function toggles(say: Say) {
    const toggle = kit.toggleButton({
        label: 'Strong',
        icon: 'bold',
        iconOnly: true,
        test: 'kit.toggle',
        onToggle: (pressed) => say(`toggle: ${pressed}`),
    });
    const mixedToggle = kit.toggleButton({
        label: 'Emphasis',
        icon: 'italic',
        iconOnly: true,
        pressed: 'mixed',
        test: 'kit.toggle-mixed',
        onToggle: (pressed) => say(`toggle-mixed: ${pressed}`),
    });
    return [toggle, mixedToggle];
}

export function buttonsGroup(say: Say) {
    const loading = kit.button({ label: 'Export', test: 'kit.button-loading' });
    loading.addEventListener('click', () => {
        loading.setLoading(true);
        say('loading: on');
        setTimeout(() => {
            loading.setLoading(false);
            say('loading: off');
        }, 600);
    });
    const [toggle, mixedToggle] = toggles(say);
    return group(
        'Buttons',
        kit.button({ label: 'Apply', test: 'kit.button', onClick: () => say('button: Apply') }),
        kit.button({
            label: 'Create',
            variant: 'primary',
            test: 'kit.button-primary',
            onClick: () => say('button: Create'),
        }),
        kit.button({
            label: 'Delete',
            disabled: 'Choose a row first.',
            test: 'kit.button-disabled',
        }),
        loading,
        kit.button({
            label: 'Find',
            icon: 'search',
            iconOnly: true,
            test: 'kit.button-icon',
            onClick: () => say('button: Find'),
        }),
        toggle,
        mixedToggle,
        kit.segmented({
            label: 'Alignment',
            choices: alignments,
            value: 'start',
            test: 'kit.segmented',
            onChange: (v) => say(`segmented: ${v}`),
        }),
        kit.segmented({
            label: 'Alignment of the selection',
            choices: alignments,
            value: null,
            test: 'kit.segmented-mixed',
            onChange: (v) => say(`segmented-mixed: ${v}`),
        }),
    );
}
