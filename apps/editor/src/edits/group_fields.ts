// The group's fields in Properties. Fractions stay exact in both directions. The engine
// admits each value, including any constraints between fields (LANGUAGE §5).
import type { ShadePart, SignedInches, TreeField, TreeValue } from '../protocol';
import { refusal } from '../messages/say';
import { inchesOf, rational, signedInches, times } from './geometry';

type GroupEdit = { field: TreeField; value: TreeValue; part?: ShadePart };
type Text = (id: string) => string;

const ratio = { n: 1n, d: 1n };
const percent = { n: 100n, d: 1n };
const mm = { n: 127n, d: 5n };

const read = (text: string, { n, d } = ratio) =>
    inchesOf(times(rational(signedInches(text)), { n: d, d: n }));

export function groupText(q: SignedInches | null, unit?: '%' | 'mm') {
    if (!q) return '';
    const scale = unit === '%' ? percent : unit === 'mm' ? mm : ratio;
    const value = inchesOf(times(rational(q), scale));
    return (
        (value.negative ? '-' : '') +
        value.numerator +
        (value.denominator === '1' ? '' : '/' + value.denominator)
    );
}

// The two dimensions are one edit. A single scale means both axes.
function pair(
    field: 'position' | 'box' | 'origin' | 'scale' | 'shadow',
    x: string,
    y: string,
): GroupEdit {
    const unit = field === 'shadow' ? mm : field === 'scale' ? percent : ratio;
    if (field !== 'scale' && !!x !== !!y)
        throw refusal(field === 'box' ? 'layers.both-width-height' : 'layers.both-x-y');
    const value = x || y ? [read(x || y, unit), read(y || x, unit)] : null;
    return field === 'shadow' ? { field, value, part: 'offset' } : { field, value };
}

function effect(field: 'shadow' | 'glow', name: string, value: string, text: Text): GroupEdit {
    switch (name) {
        case 'on':
            return { field, part: 'effect', value: value ? true : null };
        case 'paint':
            return {
                field,
                part: 'paint',
                value: { rgb: [1, 3, 5].map((i) => parseInt(value.slice(i, i + 2), 16)) },
            };
        case 'swatch':
            return { field, part: 'paint', value };
        case 'opacity':
            return { field, part: 'opacity', value: value ? read(value, percent) : null };
        case 'blur':
            return { field, part: 'blur', value: value ? read(value, mm) : null };
        default:
            return pair('shadow', text('shadow-x'), text('shadow-y'));
    }
}

export function groupEdit(field: string, text: Text): GroupEdit | null {
    const value = text(field);
    const [which, part] = field.split('-');
    if (which === 'shadow' || which === 'glow')
        return part === 'swatch' && !value ? null : effect(which, part, value, text);
    switch (field) {
        case 'x':
        case 'y':
            return pair('position', text('x'), text('y'));
        case 'width':
        case 'height':
            return pair('box', text('width'), text('height'));
        case 'origin-x':
        case 'origin-y':
            return pair('origin', text('origin-x'), text('origin-y'));
        case 'scale-x':
        case 'scale-y':
            return pair('scale', text('scale-x'), text('scale-y'));
        case 'skew':
        case 'skew-y': {
            const x = text('skew'),
                y = text('skew-y');
            return { field: 'skew', value: x || y ? [read(x || '0'), read(y || '0')] : null };
        }
        case 'rotation':
        case 'opacity':
            return {
                field,
                value: value ? read(value, field === 'opacity' ? percent : ratio) : null,
            };
        case 'gap':
        case 'feather': {
            if (!value) return { field, value: null };
            const length = read(value, mm);
            return { field, value: field === 'gap' && length.numerator === '0' ? null : length };
        }
        case 'rows':
        case 'columns':
            if (!/^[1-9][0-9]{0,4}$/.test(value) || Number(value) > 65535)
                throw refusal('layers.grid-count');
            return { field, value: { numerator: value, denominator: '1', negative: false } };
        case 'fit':
        case 'content-align':
        case 'blend':
        case 'arrange':
        case 'clip':
        case 'mask':
            return { field, value: value || null };
        default:
            return null;
    }
}
