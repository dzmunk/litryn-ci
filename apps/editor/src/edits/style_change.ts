// The change a field of the Edit Style dialog writes on a named style (LANGUAGE §6): the typed
// text checked and turned into the style's intention, or why it is refused. Reset removes the
// option the style writes, so it takes its base style's value again. The native planners check
// every value again.
import { HYPHENATE_ACROSS } from '../../host/protocol_constants.mjs';
import { say, shown } from '../messages/say';
import { inches } from './geometry';
import { compositionValue } from './typography_units';
import { amountsValue } from './protrusion_amounts';
import type { BoxCorner, BoxEdge, BoxField, PublishingChange, TextStyleField } from '../protocol';
import { MOST_COLUMNS, parseLength, typedUnit } from './pages';
import { STYLE_FIELDS, type StyleField } from './style_fields';

type Change = PublishingChange | string;
type ParagraphChange = Extract<PublishingChange, { kind: 'style-paragraph' }>;

const NAME = /^[A-Za-z_][A-Za-z0-9_-]*$/;
const BOOLEAN = ['true', 'false'];

/** A whole number from `min` to `max`, or null. */
function count(text: string, min: number, max: number): number | null {
    if (!/^\d{1,9}$/.test(text)) return null;
    const n = Number(text);
    return n >= min && n <= max ? n : null;
}

/** A length as the box option takes it: points, with at most four decimals. */
function points(text: string): string | null {
    const length = parseLength(text);
    if (typeof length === 'string') return null;
    const n = BigInt(length.numerator) * 72n * 10000n,
        d = BigInt(length.denominator);
    if (n % d) return null;
    const tenths = n / d;
    if (tenths >= 100000000n) return null;
    const whole = String(tenths / 10000n),
        part = String(tenths % 10000n)
            .padStart(4, '0')
            .replace(/0+$/, '');
    return part ? `${whole}.${part}` : whole;
}

/** A `font-family` list as typed: names separated by commas, each bare or quoted, the whole
 * bare or in brackets as Source writes a list; null when a name is empty. */
function familyList(text: string): string[] | null {
    let t = text.trim();
    if (t.startsWith('[') && t.endsWith(']')) t = t.slice(1, -1);
    const names = t.split(',').map((n) =>
        n
            .trim()
            .replace(/^"(.*)"$/, '$1')
            .trim(),
    );
    return names.every(Boolean) ? names : null;
}

/** The byte that separates a family list's names on the wire (LITRYN_FONT_FAMILY_SEPARATOR). */
const FAMILY_SEPARATOR = '\u001f';

function propertyChange(style: string, name: string, text: string): Change {
    const field = name as TextStyleField;
    const change: PublishingChange = { kind: 'style-property', style, field, inherit: false };
    if (field === 'font-size') {
        const size = parseLength(text);
        if (typeof size === 'string') return size;
        if (size.numerator === '0') return say('edits.size-zero');
        change.value = size;
        const unit = typedUnit(text);
        if (unit) change.unit = unit;
    } else if (field === 'color') {
        const hex = /^#([0-9a-f]{6})$/i.exec(text);
        if (hex) change.value = { numerator: String(parseInt(hex[1]!, 16)), denominator: '1' };
        else if (NAME.test(text)) change.text = text;
        else return say('edits.colour');
    } else if (field === 'font-weight') {
        if (BOOLEAN.includes(text)) change.boolean = text === 'true';
        else if (count(text, 1, 1000) !== null) change.text = text;
        else return say('edits.weight');
    } else if (field === 'italic') {
        if (BOOLEAN.includes(text)) change.boolean = text === 'true';
        else if (text === 'toggle') change.text = text;
        else return say('edits.listed-value');
    } else if (field === 'underline' || field === 'overline') {
        if (text === 'true' || text === 'none') change.boolean = text === 'true';
        else if (text === '(skip: false)') change.text = text;
        else return say('edits.listed-value');
    } else if (field === 'font-family' && text) {
        // One family, or a list in order: each character takes the first with it.
        const names = familyList(text);
        if (!names) return say('edits.family-list');
        change.text = names.join(FAMILY_SEPARATOR);
    } else if (text) change.text = text;
    else return say('edits.value-or-reset');
    return change;
}

/** Two or more columns, or one for `none`, as the engine counts them. */
const columnsOrNone = (text: string) => (text === 'none' ? 1 : count(text, 2, MOST_COLUMNS));

/** A paragraph field's counted or chosen value. */
function paragraphValue(change: ParagraphChange, field: StyleField, text: string): string | null {
    const name = field.name;
    if (name === 'break-before') {
        if (!field.choices!.some((c) => c.value === text)) return say('edits.choose-break');
        change.breakBefore = text as ParagraphChange['breakBefore'];
    } else if (name === 'first-line-style') {
        if (!NAME.test(text)) return say('edits.first-line-style');
        change.name = text;
    } else if (name === 'span') {
        const span = text === 'all' ? 0 : columnsOrNone(text);
        if (span === null) return say('edits.span');
        change.count = span;
    } else if (name === 'split') {
        const lanes = columnsOrNone(text);
        if (lanes === null) return say('edits.split');
        change.count = lanes;
    } else if (name === 'hyphenate-across') {
        // The engine's number of `hyphenate-across`'s word (LANGUAGE §6).
        const across = HYPHENATE_ACROSS.indexOf(text as (typeof HYPHENATE_ACROSS)[number]);
        if (across < 0) return say('edits.listed-value');
        change.count = across;
    } else if (field.kind === 'choice' || field.kind === 'check') {
        if (!BOOLEAN.includes(text)) return say('edits.listed-value');
        change.count = text === 'true' ? 1 : 0;
    } else {
        // A count without a most (keep-with-next) takes any whole number of lines.
        const n = count(text, field.min!, field.max ?? Number.MAX_SAFE_INTEGER);
        if (n === null)
            return field.max === undefined
                ? say('edits.line-count')
                : say('edits.whole-number', { min: field.min!, max: field.max });
        if (name === 'keep-with-next') change.keepWithNext = n;
        else change.count = n;
    }
    return null;
}

function paragraphChange(style: string, field: StyleField, text: string): Change {
    const change: ParagraphChange = {
        kind: 'style-paragraph',
        style,
        field: field.name as ParagraphChange['field'],
        inherit: false,
    };
    if (field.kind !== 'length') return paragraphValue(change, field, text) ?? change;
    // A hanging first line (LANGUAGE §4) goes back toward the start edge.
    const hanging = field.name === 'first-indent' && text.startsWith('-');
    if (field.name === 'leading' && text.endsWith('em')) {
        try {
            const value = inches(text.slice(0, -2));
            if (value.numerator === '0') return say('edits.leading-zero');
            return { ...change, unit: 'em', value };
        } catch (error) {
            return shown(error);
        }
    }
    const length = parseLength(hanging ? text.slice(1) : text);
    if (typeof length === 'string') return length;
    if ((hanging || field.name === 'leading') && length.numerator === '0')
        return say(hanging ? 'edits.hanging-zero' : 'edits.leading-zero');
    change.value = length;
    const unit = typedUnit(hanging ? text.slice(1) : text);
    if (unit) change.unit = unit;
    if (hanging) change.negative = true;
    return change;
}

function compositionChange(style: string, name: string, text: string): Change {
    const field = name as Extract<PublishingChange, { kind: 'style-composition' }>['field'];
    if (name === 'protrusion-amounts') {
        // The list's entries, spelled natively; none writes `[]`.
        const entries = amountsValue(text);
        if (typeof entries === 'string') return entries;
        return {
            kind: 'style-composition',
            style,
            field,
            inherit: false,
            value: entries.length ? entries : 0,
        };
    }
    const checked = compositionValue(name, text);
    if (typeof checked === 'string') return checked;
    return { kind: 'style-composition', style, field, inherit: false, value: checked.value };
}

const BOX: Record<string, [BoxField, BoxEdge?]> = {
    fill: ['fill'],
    stroke: ['stroke'],
    'stroke-width': ['stroke-width'],
    'rule-top': ['edge-paint', 'top'],
    'rule-top-width': ['edge-width', 'top'],
    'rule-bottom': ['edge-paint', 'bottom'],
    'rule-bottom-width': ['edge-width', 'bottom'],
    corner: ['corner'],
    inset: ['inset'],
    'inset-top': ['inset-top'],
    'inset-right': ['inset-right'],
    'inset-bottom': ['inset-bottom'],
    'inset-left': ['inset-left'],
    'box-width': ['box-width'],
};

function boxChange(style: string, field: StyleField, text: string, corner?: BoxCorner): Change {
    const [box, edge] = BOX[field.name]!;
    let value: string | null = text;
    if (field.kind === 'length') value = points(text);
    else if (box === 'box-width')
        value = text === 'column' || text === 'text' ? text : points(text);
    else if (!NAME.test(text)) value = null;
    if (value === null)
        return field.kind === 'text' && box !== 'box-width'
            ? say('edits.none-or-colour')
            : say('edits.points');
    return {
        kind: 'box-edit',
        box: style,
        field: box,
        value,
        style: true,
        ...(edge ? { edge } : {}),
        ...(corner ? { corner } : {}),
    };
}

/** The field of the Edit Style dialog for option `name`. */
export const styleField = (name: string) => STYLE_FIELDS.find((f) => f.name === name);

/** The change a field writes on `style` from the text typed in it, or why it is refused. */
export function styleChange(style: string, field: StyleField, typed: string): Change {
    const text = typed.trim();
    if (field.target === 'property') return propertyChange(style, field.name, text);
    if (field.target === 'paragraph') return paragraphChange(style, field, text);
    if (field.target === 'composition') return compositionChange(style, field.name, text);
    return boxChange(style, field, text);
}

/** The change that removes the option `style` writes for a field, or why there is none. */
export function styleReset(style: string, field: StyleField): Change {
    const name = field.name;
    if (field.target === 'property')
        return { kind: 'style-property', style, field: name as TextStyleField, inherit: true };
    if (field.target === 'paragraph')
        return {
            kind: 'style-paragraph',
            style,
            field: name as ParagraphChange['field'],
            inherit: true,
        };
    if (field.target === 'composition')
        return {
            kind: 'style-composition',
            style,
            field: name as Extract<PublishingChange, { kind: 'style-composition' }>['field'],
            inherit: true,
        };
    // An empty value takes the style's own part away (litryn_publishing_box_edit); none and 0
    // are values a style writes, standing over what it is based on.
    const [box, edge] = BOX[name]!;
    return {
        kind: 'box-edit',
        box: style,
        field: box,
        value: '',
        style: true,
        ...(edge ? { edge } : {}),
    };
}
