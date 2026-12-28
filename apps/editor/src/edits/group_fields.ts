// What Properties' fields write on a group, or on one object's turn, scale and effects (LANGUAGE
// §5), exactly as typed: a length in its unit, an angle in degrees, a share in percent, each of the
// last two a fraction too. The engine admits each value, and what fields need of one another.
import type { ShadePart, SignedInches, TreeField, TreeValue } from '../protocol';
import { Refusal, refusal } from '../messages/say';
import { inchesOf, rational, signedInches, times } from './geometry';
import { parseSignedLength } from './pages';
import { hexChannels } from './paint_values';

type GroupEdit = { field: TreeField; value: TreeValue; part?: ShadePart };
/** What a field holds now, '' for nothing. */
type Text = (name: string) => string;
type Read = (text: string) => SignedInches;

const ZERO: SignedInches = { numerator: '0', denominator: '1', negative: false };
/** How far a shadow moves along an axis that gives none: 1mm. */
const SHADOW: SignedInches = { numerator: '5', denominator: '127', negative: false };

const number: Read = (text) => signedInches(text.replace(/\s*[%°]$/, ''));
const percent: Read = (text) => inchesOf(times(rational(number(text)), { n: 1n, d: 100n }));
const length: Read = (text) => {
    const q = parseSignedLength(text);
    if (typeof q === 'string') throw new Refusal(q);
    return q;
};

/** One option of two halves, each its field's: a half left empty is `missing` beside the other,
 * and both empty write none. */
function pair(
    text: Text,
    [first, second]: readonly [string, string],
    read: Read,
    missing: (other: SignedInches) => SignedInches,
) {
    const [a, b] = [first, second].map((name) => (text(name) ? read(text(name)) : null));
    if (a) return [a, b ?? missing(a)];
    return b ? [missing(b), b] : null;
}

function effect(field: 'shadow' | 'glow', part: string, text: Text): GroupEdit {
    const value = text(`${field}-${part}`);
    switch (part) {
        case 'on':
            return { field, part: 'effect', value: value ? true : null };
        case 'paint': {
            const rgb = hexChannels(value);
            return { field, part, value: rgb ? { rgb } : value || null };
        }
        case 'opacity':
            return { field, part, value: value ? percent(value) : null };
        case 'blur':
            return { field, part, value: value ? length(value) : null };
        default: {
            const offset = pair(text, ['shadow-x', 'shadow-y'], length, () => SHADOW);
            return { field, part: 'offset', value: offset };
        }
    }
}

/** A grid's rows or columns. */
function count(field: 'rows' | 'columns', value: string): GroupEdit {
    if (!/^[1-9][0-9]{0,4}$/.test(value) || Number(value) > 65535)
        throw refusal('layers.grid-count');
    return { field, value: { numerator: value, denominator: '1', negative: false } };
}

/** The change the field `name` makes, `text` what it and the others hold; null when it makes none. */
export function groupEdit(name: string, text: Text): GroupEdit | null {
    const value = text(name);
    const [which, part] = name.split('-');
    if (which === 'shadow' || which === 'glow') return effect(which, part!, text);
    switch (name) {
        case 'x':
        case 'y':
            return { field: 'position', value: pair(text, ['x', 'y'], length, () => ZERO) };
        case 'width':
        case 'height': {
            if (!text('width') !== !text('height')) throw refusal('layers.both-width-height');
            return { field: 'box', value: pair(text, ['width', 'height'], length, () => ZERO) };
        }
        case 'origin-x':
        case 'origin-y': {
            const origin = pair(text, ['origin-x', 'origin-y'], length, () => ZERO);
            return { field: 'origin', value: origin };
        }
        // One scale means both axes.
        case 'scale-x':
        case 'scale-y':
            return {
                field: 'scale',
                value: pair(text, ['scale-x', 'scale-y'], percent, (other) => other),
            };
        case 'skew':
        case 'skew-y':
            return { field: 'skew', value: pair(text, ['skew', 'skew-y'], number, () => ZERO) };
        case 'rotation':
            return { field: name, value: value ? number(value) : null };
        case 'opacity':
            return { field: name, value: value ? percent(value) : null };
        case 'gap':
        case 'feather': {
            const typed = value ? length(value) : null;
            return { field: name, value: typed?.numerator === '0' ? null : typed };
        }
        case 'rows':
        case 'columns':
            return count(name, value);
        case 'fit':
        case 'content-align':
        case 'blend':
        case 'arrange':
        case 'clip':
        case 'mask':
            return { field: name, value: value || null };
        default:
            return null;
    }
}
