// How a line goes, as rows of Properties (LANGUAGE §5): what each end is tied to and at which point
// of it, its route and turns, and where its label stands. What a line does not use does not show:
// the point of an end that is tied to nothing, the turns of a straight line, the label's place of
// one without a label.
import { type LineEndName, POINTS, readEnd } from '../../edits/line_way';
import { button } from '../kit/button';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { marked, type Marked } from './field_commit';
import { type Build, choice, length, lengthOrShare, type Spec, titled } from './field_rows';

/** A line's way as its rows show it. An end is `check.left`, `check`, or '' at a place; an option
 * '' where the line has none. */
export interface LineFacts {
    from: string;
    to: string;
    /** What an end may be tied to; null where a line cannot be. */
    objects: Choice[] | null;
    route: string;
    turnAt: string;
    corner: string;
    label: { at: string; side: string; style: string; styles: Choice[] } | null;
}

const ROUTES: Choice[] = [
    { value: 'straight', label: 'Straight' },
    { value: 'elbow', label: 'Right angles' },
];
const EDGE: Choice = { value: '', label: 'Nearest edge' };
const SIDES: Choice[] = [
    { value: '', label: 'Automatic' },
    ...titled(['top', 'bottom', 'left', 'right']),
    { value: 'center', label: 'On the line' },
];

type Rows<F> = Pick<Build<F>, 'bound' | 'write'>;
type Of<F> = (facts: F) => LineFacts;

/** What an end is tied to, and at which point of it. */
function endRows<F>(b: Rows<F>, of: Of<F>, name: LineEndName, object: Spec, point: Spec) {
    let held = readEnd('');
    const read = (f: F) => (held = readEnd(of(f)[name]));
    return {
        name,
        object: choice(
            b,
            object,
            (f) => [{ value: '', label: 'A place' }, ...(of(f).objects ?? [])],
            (f) => ({ value: read(f).object }),
            (value, field) => b.write(name, field, value),
        ),
        point: choice(
            b,
            point,
            [EDGE, ...titled(POINTS)],
            (f) => ({ value: read(f).point }),
            (value, field) => b.write(name, field, `${held.object}${value && `.${value}`}`),
        ),
    };
}

/** Where the turns of a line with right angles are, and how round. */
const turnRows = <F>(b: Rows<F>, of: Of<F>) => [
    length(b, 'turn-at', { label: 'First turn', test: 'line.turn-at' }, (f) => ({
        value: of(f).turnAt,
        inForce: 'Middle',
    })),
    length(b, 'corner', { label: 'Corner', test: 'line.corner' }, (f) => ({
        value: of(f).corner,
        inForce: '0pt',
    })),
];

/** Where a line's label stands, and what its text looks like. */
const labelRows = <F>(b: Rows<F>, of: Of<F>) => [
    lengthOrShare(b, 'label-at', { label: 'Label at', test: 'line.label-at' }, (f) => ({
        value: of(f).label?.at ?? '',
        inForce: 'Longest piece',
    })),
    choice(
        b,
        { label: 'Label side', test: 'line.label-side' },
        SIDES,
        (f) => ({ value: of(f).label?.side ?? '' }),
        (value, field) => b.write('label-side', field, value),
    ),
    choice(
        b,
        { label: 'Label style', test: 'line.label-style' },
        (f) => [{ value: '', label: 'None' }, ...(of(f).label?.styles ?? [])],
        (f) => ({ value: of(f).label?.style ?? '' }),
        (value, field) => b.write('label-style', field, value),
    ),
];

/** The rows over what the facts say of the line, and what shows those that apply. `addLabel` writes
 * a label where the line has none, for typing. */
export function lineRows<F>(b: Rows<F>, of: Of<F>, addLabel: (self: Marked) => void) {
    const from = { label: 'From', test: 'line.from' };
    const to = { label: 'To', test: 'line.to' };
    const ends = [
        endRows(b, of, 'from', from, { label: 'From point', test: 'line.from-point' }),
        endRows(b, of, 'to', to, { label: 'To point', test: 'line.to-point' }),
    ];
    const route = choice(
        b,
        { label: 'Route', test: 'line.route' },
        ROUTES,
        (f) => ({ value: of(f).route }),
        (value, field) => b.write('route', field, value),
    );
    const turns = turnRows(b, of);
    const add = marked(button({ label: 'Add Label', test: 'line.add-label' }), addLabel);
    const remove = marked(button({ label: 'Remove Label', test: 'line.remove-label' }), (self) =>
        b.write('label', self, ''),
    );
    const label = [...labelRows(b, of), remove];
    const objects = ends.flatMap(({ object, point }) => [object, point]);
    return {
        elements: [...objects, route, ...turns, ...label, add],
        show(facts: LineFacts) {
            for (const { object, point, name } of ends) {
                object.hidden = !facts.objects;
                point.hidden = !facts.objects || !facts[name];
            }
            for (const row of turns) row.hidden = facts.route !== 'elbow';
            for (const row of label) row.hidden = !facts.label;
            add.hidden = !!facts.label;
        },
    };
}
