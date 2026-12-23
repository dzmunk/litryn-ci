// The group's properties (LANGUAGE §5). Keep the engine's exact inch fractions editable.
// Angles and percentages are ratios. Effect lengths and the gap are in millimetres.
import { button } from '../kit/button';
import { hooked, make } from '../kit/dom';
import { fieldShell, type KitField } from '../kit/field';
import { pointed } from '../kit/quantity';
import { panelSection } from '../kit/section';
import { align, fits } from './fitting_choices';
import { titled } from './field_rows';

type Spec = {
    name: string;
    label: string;
    test: string;
    type?: 'color' | 'checkbox';
    choices?: { label: string; value: string }[];
    empty?: string;
    title?: string;
    /** The value in force when the group writes none, shown muted (an identity transform). */
    unset?: string;
};

const blend = [
    'multiply',
    'screen',
    'overlay',
    'darken',
    'lighten',
    'color-dodge',
    'color-burn',
    'hard-light',
    'soft-light',
    'difference',
    'exclusion',
    'hue',
    'saturation',
    'color',
    'luminosity',
];

const position: Spec[] = [
    { name: 'x', label: 'X (in)', test: 'group.x' },
    { name: 'y', label: 'Y (in)', test: 'group.y' },
    { name: 'width', label: 'Width (in)', test: 'group.width' },
    { name: 'height', label: 'Height (in)', test: 'group.height' },
];
const transform: Spec[] = [
    {
        name: 'rotation',
        label: 'Rotation (°)',
        test: 'group.rotation',
        title: 'Positive angles turn counter-clockwise.',
        unset: '0',
    },
    { name: 'skew', label: 'Skew X (°)', test: 'group.skew', unset: '0' },
    { name: 'skew-y', label: 'Skew Y (°)', test: 'group.skew-y', unset: '0' },
    {
        name: 'scale-x',
        label: 'Scale X (%)',
        test: 'group.scale-x',
        title: 'A negative scale reflects.',
        unset: '100',
    },
    {
        name: 'scale-y',
        label: 'Scale Y (%)',
        test: 'group.scale-y',
        title: 'A negative scale reflects.',
        unset: '100',
    },
    { name: 'origin-x', label: 'Origin X (in)', test: 'group.origin-x' },
    { name: 'origin-y', label: 'Origin Y (in)', test: 'group.origin-y' },
];
const arrange: Spec[] = [
    {
        name: 'arrange',
        label: 'Arrange',
        test: 'group.arrange',
        choices: titled(['row', 'column', 'grid']),
        empty: 'None',
    },
    { name: 'columns', label: 'Columns', test: 'group.columns' },
    { name: 'rows', label: 'Rows', test: 'group.rows' },
    { name: 'gap', label: 'Gap (mm)', test: 'group.gap', unset: '0' },
    { name: 'content-align', label: 'Content align', test: 'group.content-align', choices: align },
];
const fitting: Spec[] = [
    {
        name: 'fit',
        label: 'Fit',
        test: 'group.fit',
        choices: fits,
        empty: 'None',
    },
    { name: 'clip', label: 'Clip', test: 'group.clip', choices: [] },
    { name: 'mask', label: 'Mask', test: 'group.mask', choices: [] },
];
const effects: Spec[] = [
    { name: 'opacity', label: 'Opacity (%)', test: 'group.opacity', unset: '100' },
    { name: 'blend', label: 'Blend', test: 'group.blend', choices: titled(blend), empty: 'Normal' },
    { name: 'feather', label: 'Feather (mm)', test: 'group.feather', unset: '0' },
];
const shadow: Spec[] = [
    { name: 'shadow-on', label: 'Shadow', test: 'group.shadow-on', type: 'checkbox' },
    { name: 'shadow-paint', label: 'Colour', test: 'group.shadow-paint', type: 'color' },
    { name: 'shadow-swatch', label: 'Swatch', test: 'group.shadow-swatch', choices: [] },
    { name: 'shadow-x', label: 'Offset X (mm)', test: 'group.shadow-x' },
    { name: 'shadow-y', label: 'Offset Y (mm)', test: 'group.shadow-y' },
    { name: 'shadow-blur', label: 'Blur (mm)', test: 'group.shadow-blur' },
    { name: 'shadow-opacity', label: 'Opacity (%)', test: 'group.shadow-opacity' },
];
const glow: Spec[] = [
    { name: 'glow-on', label: 'Glow', test: 'group.glow-on', type: 'checkbox' },
    { name: 'glow-paint', label: 'Colour', test: 'group.glow-paint', type: 'color' },
    { name: 'glow-swatch', label: 'Swatch', test: 'group.glow-swatch', choices: [] },
    { name: 'glow-blur', label: 'Blur (mm)', test: 'group.glow-blur' },
    { name: 'glow-opacity', label: 'Opacity (%)', test: 'group.glow-opacity' },
];

function control(spec: Spec) {
    if (spec.choices) {
        const select = make('select', 'kit-field__input');
        if (spec.empty) select.add(new Option(spec.empty, ''));
        for (const { value, label } of spec.choices) select.add(new Option(label, value));
        return select;
    }
    const input = make('input');
    input.type = spec.type ?? 'text';
    if (spec.type !== 'checkbox') input.className = 'kit-field__input';
    if (!spec.type) {
        input.maxLength = 45;
        if (spec.name === 'columns' || spec.name === 'rows') {
            input.maxLength = 5;
            input.inputMode = 'numeric';
        }
        if (spec.unset) input.placeholder = spec.unset;
    }
    return input;
}

export type GroupRows = Record<string, KitField<HTMLInputElement | HTMLSelectElement>>;

export function groupRows(commit: (name: string, flip?: boolean) => void) {
    const root = make('div', 'properties');
    const rows: GroupRows = {};
    const section = (title: string, specs: Spec[], options?: { test: string }) => {
        const section = panelSection({ title, ...options });
        for (const spec of specs) {
            const field = hooked(control(spec), spec.test);
            if (spec.title) field.title = spec.title;
            const row = fieldShell(spec.label, field, undefined);
            rows[spec.name] = row;
            field.addEventListener('change', () => {
                if (field.type === 'text') field.value = pointed(field.value);
                commit(spec.name);
            });
            if (field instanceof HTMLInputElement && field.type === 'text')
                field.addEventListener('keydown', (event) => {
                    if (event.key !== 'Enter' || event.isComposing) return;
                    event.preventDefault();
                    field.blur();
                });
            section.body.append(row.element);
        }
        root.append(section);
        return section;
    };
    const geometry = section('Position and size', position);
    const matrix = button({
        label: 'Remove transform matrix',
        test: 'group.matrix',
        onClick: () => commit('matrix'),
    });
    const turning = section('Transform', transform);
    const horizontal = button({
        label: 'Flip horizontal',
        test: 'object.flip-x',
        onClick: () => commit('scale-x', true),
    });
    const vertical = button({
        label: 'Flip vertical',
        test: 'object.flip-y',
        onClick: () => commit('scale-y', true),
    });
    turning.body.prepend(matrix);
    turning.body.append(horizontal, vertical);
    const arrangement = section('Arrange', arrange);
    const fit = section('Fitting', fitting);
    section('Effects', effects);
    section('Shadow', shadow, { test: 'group.shadow' });
    section('Glow', glow, { test: 'group.glow' });
    function configure(group: boolean, hasMatrix: boolean) {
        for (const section of [geometry, arrangement, fit]) section.hidden = !group;
        for (const name of ['skew', 'skew-y', 'origin-x', 'origin-y'])
            rows[name].element.hidden = !group;
        matrix.hidden = !group || !hasMatrix;
        horizontal.disabled = vertical.disabled = hasMatrix;
    }
    return { root, rows, configure };
}
