// The rows of Properties for a group (LANGUAGE §5), or for one object's turn, scale and effects: its
// place and box, its transform, how it arranges and fits what it holds, and its effects. A length
// is in any unit Litryn writes, as every object's is; an angle is in degrees and a share in percent.
import { say } from '../../messages/say';
import { button } from '../kit/button';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { showRead } from '../kit/field';
import { type KitSection, panelSection } from '../kit/section';
import { marked, pairRow, turned } from './field_commit';
import { type Build, choice, length, number, paint, showBound, titled } from './field_rows';
import { align, fits } from './fitting_choices';
import type { GroupFacts } from './group_facts';

type Rows = Build<GroupFacts>;
/** A field: its name, by which it reads and writes, its label and hook, the letter in place of its
 * label, what holds where the group writes nothing, and why it cannot be set now. */
interface Row {
    name: string;
    label: string;
    test: string;
    lead?: string;
    unset?: string;
    title?: string;
    off?: (facts: GroupFacts) => string;
}

const BLENDS = [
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
const none = (label: string): Choice => ({ value: '', label });
const matrixed = (f: GroupFacts) => (f.matrix ? say('properties.by-matrix') : '');
const ungridded = (f: GroupFacts) => (f.arrange === 'grid' ? '' : say('properties.grid-only'));
const unarranged = (f: GroupFacts) => (f.arrange === 'none' ? say('properties.not-arranged') : '');

const shown =
    ({ name, unset = '', title, off }: Row) =>
    (f: GroupFacts) => ({ value: f.values[name] ?? '', inForce: unset, title, off: off?.(f) });

const lengthOf = (b: Rows, row: Row) => length(b, row.name, row, shown(row));
const degrees = (b: Rows, row: Row) => number(b, row.name, { ...row, unit: '°' }, shown(row));
const percent = (b: Rows, row: Row) => number(b, row.name, { ...row, unit: '%' }, shown(row));
const count = (b: Rows, row: Row) =>
    number(b, row.name, { ...row, count: { min: 1, max: 65535 } }, shown(row));
const from = (b: Rows, row: Row, choices: Choice[] | ((f: GroupFacts) => Choice[])) =>
    choice(b, row, choices, shown(row), (value, field) => b.write(row.name, field, value));

const place = (b: Rows) => [
    pairRow(
        lengthOf(b, { name: 'x', label: 'X', lead: 'X', test: 'group.x', off: matrixed }),
        lengthOf(b, { name: 'y', label: 'Y', lead: 'Y', test: 'group.y', off: matrixed }),
    ),
    pairRow(
        lengthOf(b, { name: 'width', label: 'Width', lead: 'W', test: 'group.width' }),
        lengthOf(b, { name: 'height', label: 'Height', lead: 'H', test: 'group.height' }),
    ),
];

/** Its turn and scale; `own` are a whole group's alone. */
function transform(b: Rows) {
    const reflects = 'A negative scale reflects.';
    const turn = degrees(b, {
        name: 'rotation',
        label: 'Rotation',
        test: 'group.rotation',
        unset: '0',
        title: 'Positive angles turn counter-clockwise.',
        off: matrixed,
    });
    const scale = [
        percent(b, {
            name: 'scale-x',
            label: 'Scale X',
            test: 'group.scale-x',
            unset: '100',
            title: reflects,
            off: matrixed,
        }),
        percent(b, {
            name: 'scale-y',
            label: 'Scale Y',
            test: 'group.scale-y',
            unset: '100',
            title: reflects,
            off: matrixed,
        }),
    ];
    const zero = { unset: '0', off: matrixed };
    const own = [
        degrees(b, { name: 'skew', label: 'Skew X', test: 'group.skew', ...zero }),
        degrees(b, { name: 'skew-y', label: 'Skew Y', test: 'group.skew-y', ...zero }),
        lengthOf(b, { name: 'origin-x', label: 'Origin X', test: 'group.origin-x', ...zero }),
        lengthOf(b, { name: 'origin-y', label: 'Origin Y', test: 'group.origin-y', ...zero }),
    ];
    return { rows: [turn, ...own.slice(0, 2), ...scale, ...own.slice(2)], own };
}

const arrangement = (b: Rows) => [
    from(b, { name: 'arrange', label: 'Arrange', test: 'group.arrange' }, [
        none('None'),
        ...titled(['row', 'column', 'grid']),
    ]),
    count(b, { name: 'columns', label: 'Columns', test: 'group.columns', off: ungridded }),
    count(b, { name: 'rows', label: 'Rows', test: 'group.rows', off: ungridded }),
    lengthOf(b, { name: 'gap', label: 'Gap', test: 'group.gap', unset: '0', off: unarranged }),
    from(
        b,
        {
            name: 'content-align',
            label: 'Content align',
            test: 'group.content-align',
            off: (f) => (f.values.fit ? '' : unarranged(f)),
        },
        align,
    ),
];

const fitting = (b: Rows) => [
    from(
        b,
        {
            name: 'fit',
            label: 'Fit',
            test: 'group.fit',
            title: 'Scales what the group holds into its width and height.',
            off: (f) => (f.boxed ? '' : say('properties.no-box-to-fit')),
        },
        [none('None'), ...fits],
    ),
    from(b, { name: 'clip', label: 'Clip', test: 'group.clip' }, (f) => f.clips),
    from(b, { name: 'mask', label: 'Mask', test: 'group.mask' }, (f) => f.masks),
];

const effects = (b: Rows) => [
    percent(b, { name: 'opacity', label: 'Opacity', test: 'group.opacity', unset: '100' }),
    from(b, { name: 'blend', label: 'Blend', test: 'group.blend' }, [
        none('Normal'),
        ...titled(BLENDS),
    ]),
    lengthOf(b, { name: 'feather', label: 'Feather', test: 'group.feather', unset: '0' }),
];

/** An effect's rows. Without the effect each shows what it would have, and one given turns it on. */
const colour = (b: Rows, row: Row) =>
    paint(b, row.name, row, (f) => ({ ...shown(row)(f), none: false }));

const shadow = (b: Rows) => [
    colour(b, {
        name: 'shadow-paint',
        label: 'Colour',
        test: 'group.shadow-paint',
        unset: 'black',
    }),
    lengthOf(b, { name: 'shadow-x', label: 'Offset X', test: 'group.shadow-x', unset: '1mm' }),
    lengthOf(b, { name: 'shadow-y', label: 'Offset Y', test: 'group.shadow-y', unset: '1mm' }),
    lengthOf(b, { name: 'shadow-blur', label: 'Blur', test: 'group.shadow-blur', unset: '1mm' }),
    percent(b, {
        name: 'shadow-opacity',
        label: 'Opacity',
        test: 'group.shadow-opacity',
        unset: '75',
    }),
];

const glow = (b: Rows) => [
    colour(b, { name: 'glow-paint', label: 'Colour', test: 'group.glow-paint', unset: 'white' }),
    lengthOf(b, { name: 'glow-blur', label: 'Blur', test: 'group.glow-blur', unset: '2mm' }),
    percent(b, { name: 'glow-opacity', label: 'Opacity', test: 'group.glow-opacity', unset: '75' }),
];

/** Shadow's or Glow's section, its switch the effect itself. */
function effectSection(
    b: Rows,
    which: 'shadow' | 'glow',
    options: { title: string; test: string; enabledTest: string },
    rows: HTMLElement[],
) {
    const section: KitSection = panelSection({
        ...options,
        enabled: false,
        onEnabled: (on) => b.write(`${which}-on`, turned(section.enabled!, on), on ? 'on' : ''),
    });
    section.body.append(...rows);
    return section;
}

function titledSection(title: string, rows: HTMLElement[]) {
    const section = panelSection({ title });
    section.body.append(...rows);
    return section;
}

/** The sections in order, and what shows a reading in them: those a single object takes, or all. */
export function groupRows(b: Rows) {
    const { rows, own } = transform(b);
    const act = (name: string, shown: Pick<Row, 'label' | 'test'>) =>
        marked(button(shown), (self) => b.write(name, self, ''));
    const matrix = act('matrix', { label: 'Remove transform matrix', test: 'group.matrix' });
    const flips = [
        act('flip-x', { label: 'Flip horizontal', test: 'object.flip-x' }),
        act('flip-y', { label: 'Flip vertical', test: 'object.flip-y' }),
    ];
    const whole = [
        titledSection('Position and size', place(b)),
        titledSection('Arrange', arrangement(b)),
        titledSection('Fitting', fitting(b)),
    ] as const;
    const turning = titledSection('Transform', [matrix, ...rows, ...flips]);
    const shadows = effectSection(
        b,
        'shadow',
        { title: 'Shadow', test: 'group.shadow', enabledTest: 'group.shadow-on' },
        shadow(b),
    );
    const glows = effectSection(
        b,
        'glow',
        { title: 'Glow', test: 'group.glow', enabledTest: 'group.glow-on' },
        glow(b),
    );
    function show(f: GroupFacts) {
        for (const element of [...whole, ...own]) element.hidden = !f.group;
        matrix.hidden = !f.group || !f.matrix;
        for (const flip of flips) flip.setDisabled(matrixed(f));
        for (const bound of b.bound) showBound(bound, f);
        showRead(shadows.enabled!, () => void (shadows.enabled!.checked = f.shadow));
        showRead(glows.enabled!, () => void (glows.enabled!.checked = f.glow));
    }
    const [position, arrange, fit] = whole;
    const sections = [position, turning, arrange, fit, titledSection('Effects', effects(b))];
    return { sections: [...sections, shadows, glows], show };
}
