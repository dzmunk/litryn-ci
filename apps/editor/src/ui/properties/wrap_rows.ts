import type { DropdownChoice as Choice } from '../kit/dropdown';
import { type Build, option, points, titled } from './field_rows';

export interface WrapFacts {
    line: boolean;
    wrap: string;
    wrapSide: string;
    wrapGap: string;
    wrapGapEdges: boolean;
}
const WRAP: Choice[] = [
    { value: 'none', label: 'None' },
    { value: 'outline', label: 'Around its outline' },
    { value: 'bounds', label: 'Around its box' },
    { value: 'jump', label: 'Jump over it' },
    { value: 'jump-column', label: 'Jump to next column' },
];
const SIDE: Choice[] = [
    { value: 'largest', label: 'Largest side' },
    { value: 'both', label: 'Both sides' },
    ...titled(['left', 'right', 'inside', 'outside']),
];

/** How text wraps it: the wrap, its gap and its side. */
export function wrapRows<F extends WrapFacts>(b: Build<F>, graphic = true) {
    return [
        option(
            b,
            'wrap',
            graphic
                ? { label: 'Wrap', test: 'graphic.wrap' }
                : { label: 'Wrap', test: 'wrap.choice' },
            (f) => WRAP.map((w) => ({ ...w, disabled: w.value === 'outline' && f.line })),
            (f) => ({ value: f.wrap }),
        ),
        points(
            b,
            graphic
                ? { label: 'Gap', test: 'graphic.wrap-gap' }
                : { label: 'Gap', test: 'wrap.gap' },
            (f) => ({
                value: f.wrapGap,
                off: !graphic && f.wrap === 'none',
                title: f.wrapGapEdges ? 'Written by edge in Source' : '',
            }),
            (value, field) => b.write('wrap-gap', field, value),
        ),
        option(
            b,
            'wrap-side',
            graphic
                ? { label: 'Side', test: 'graphic.wrap-side' }
                : { label: 'Side', test: 'wrap.side' },
            SIDE,
            (f) => ({
                value: f.wrapSide,
                off: f.wrap !== 'bounds' && f.wrap !== 'outline',
            }),
        ),
    ];
}
