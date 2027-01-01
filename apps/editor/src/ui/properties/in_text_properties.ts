// Properties for an object written in text, a figure included (EDITOR_APP "Objects in text"): where
// it stands (its anchor; its place when free, its alignment and span on lines of its own), its size
// and alternative text, its paints, and how a line goes, each field showing the option as the object writes it, or
// empty where it writes none; a paint written nowhere shows the one in force muted. A committed
// field writes that one option with what goes with it, one Undo step.
import { hexChannels } from '../../edits/paint_values';
import { quoted } from '../../edits/string_literal';
import { alternativeText } from './alternative_text';
import { type Dimensions, dimensions, showDimensions, watchFree } from './in_text_geometry';
import { make } from '../kit/dom';
import { showRead } from '../kit/field';
import { type KitPaintField, paintField } from '../kit/paint_field';
import { type KitSection, panelSection } from '../kit/section';
import { type KitSelectField, selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';
import { type Commit, type Marked, committer, refusal, showValue } from './field_commit';
import { type Build, showBound } from './field_rows';
import type { InTextFacts } from './in_text_facts';
import { type LineFacts, lineRows } from './line_rows';

const ANCHORS = [
    ['inline', 'In its line'],
    ['above', 'Above, on lines of its own'],
    ['top', 'Top of its column'],
    ['bottom', 'Bottom of its column'],
    ['outside', 'Outside margin'],
    ['inside', 'Inside margin'],
    ['free', 'Free on its page'],
] as const;
const FIGURE_ANCHORS = ANCHORS.filter(([name]) => name !== 'inline' && name !== 'free');
const ALIGN = [
    ['start', 'Start'],
    ['center', 'Centre'],
    ['end', 'End'],
    ['left', 'Left'],
    ['right', 'Right'],
    ['outside', 'Outside'],
    ['inside', 'Inside'],
] as const;
const SPAN = [
    ['', 'Its column'],
    ['all', 'All columns'],
    ['2', '2 columns'],
    ['3', '3 columns'],
    ['4', '4 columns'],
] as const;

const choices = (list: readonly (readonly [string, string])[]) =>
    list.map(([value, label]) => ({ value, label }));

/** A paint given in its field, as the document writes it. */
export function writtenPaint(value: string): string {
    const rgb = hexChannels(value);
    return rgb ? `(r: ${rgb[0]}, g: ${rgb[1]}, b: ${rgb[2]})` : value;
}

type Sections = Record<'place' | 'size' | 'paint' | 'line', KitSection>;
type Fields = Dimensions & {
    anchor: KitSelectField;
    fill: KitPaintField;
    stroke: KitPaintField;
    align: KitSelectField;
    span: KitSelectField;
};

/** A field's name, its label and its hook. */
type Spec<N> = { name: N; label: string; test: string };

function createFields(write: (name: keyof Fields, field: Marked, value: string) => void) {
    const paint = (o: Spec<'fill' | 'stroke'>) => {
        const field = paintField({
            label: o.label,
            test: o.test,
            onCommit: (value) => write(o.name, field, writtenPaint(value)),
        });
        field.setNone(true);
        return field;
    };
    const select = (o: Spec<'anchor' | 'align' | 'span'>, list: Parameters<typeof choices>[0]) => {
        const field = selectField({
            label: o.label,
            choices: choices(list),
            test: o.test,
            onChange: (value) => write(o.name, field, value),
        });
        return field;
    };
    return {
        align: select({ name: 'align', label: 'Align', test: 'in-text.align' }, ALIGN),
        span: select({ name: 'span', label: 'Span', test: 'in-text.span' }, SPAN),
        anchor: select({ name: 'anchor', label: 'Anchor', test: 'in-text.anchor' }, ANCHORS),
        ...dimensions(write, {
            x: { test: 'in-text.x' },
            y: { test: 'in-text.y' },
            width: { test: 'in-text.width' },
            height: { test: 'in-text.height' },
        }),
        fill: paint({ name: 'fill', label: 'Fill', test: 'in-text.fill' }),
        stroke: paint({ name: 'stroke', label: 'Stroke', test: 'in-text.stroke' }),
    } satisfies Fields;
}

type Alternative = ReturnType<typeof alternativeText>;
type Way = ReturnType<typeof createWay>;

/** The rows of how a line goes, and what shows them. */
function createWay(
    write: (name: string, field: Marked, value: string) => void,
    addLabel: (self: Marked) => void,
) {
    const bound: Build<LineFacts>['bound'] = [];
    const rows = lineRows({ bound, write }, (way: LineFacts) => way, addLabel);
    return {
        elements: rows.elements,
        show(way: LineFacts) {
            for (const each of bound) showBound(each, way);
            rows.show(way);
        },
    };
}

/** Shows the facts' values in the fields and the sections that apply. */
function show(facts: InTextFacts, f: Fields, alt: Alternative, sections: Sections, line: Way) {
    const w = facts.written;
    f.anchor.setChoices(choices(facts.figure ? FIGURE_ANCHORS : ANCHORS));
    const chosen = ({ control }: KitSelectField, value: string) =>
        showRead(control, () => void (control.value = value));
    chosen(f.anchor, facts.anchor);
    f.align.element.hidden = f.span.element.hidden = !facts.apart;
    // A figure's own can be taken out: the choice names where its styles, or none, place it then.
    const placed = ALIGN.find(([value]) => value === facts.align)?.[1] ?? '';
    const unwritten = [['', `Default (${placed})`]] as const;
    f.align.setChoices(choices(facts.figure ? [...unwritten, ...ALIGN] : ALIGN));
    chosen(f.align, w.align ?? (facts.figure ? '' : facts.align));
    chosen(f.span, w.span === 'none' ? '' : (w.span ?? ''));
    alt.hidden = !facts.described;
    alt.show(`${facts.owner.document}:${facts.key}`, w.alt ?? null);
    showDimensions(facts, f);
    for (const name of ['fill', 'stroke'] as const) {
        f[name].setSwatches([...facts.swatches]);
        showValue(f[name], w[name] ?? '');
        f[name].setInForce((name === 'stroke' && facts.outline) || 'none');
        f[name].element.hidden = !facts[name];
    }
    sections.size.hidden = !facts.size;
    sections.paint.hidden = !facts.fill && !facts.stroke;
    sections.line.hidden = !facts.way;
    if (facts.way) line.show(facts.way);
}

export function createInTextProperties(ui: UiContext) {
    const root = make('div', 'properties');
    root.dataset.test = 'properties.in-text';
    const commit: Commit = committer(ui, 'textObjects');
    const error = refusal(make('p'));
    error.element.dataset.test = 'in-text.error';
    let key = '';
    let document = '';
    const write = (name: string, field: Marked, value: string) =>
        commit(field, 'object.set-in-text', { document, key, name, value }, error);
    const f = createFields(write);
    const line = createWay(write, (self) => {
        const change = { document, key, name: 'label', value: 'true' };
        void commit(self, 'object.set-in-text', change, error).then(() => {
            if (!self.control.hasAttribute('aria-invalid'))
                return ui.commands.run('object.type-label', key);
        });
    });
    const alt = alternativeText({
        words: { test: 'in-text.alt' },
        decorative: { test: 'in-text.decorative' },
        async write(text) {
            const value = text === null ? '' : quoted(text);
            const change = { document, key, name: 'alt', value };
            const result = await ui.commands.run('object.set-in-text', change);
            return result.kind === 'refused' ? result.reason : '';
        },
    });
    const sections = sectionsOf(root, f, alt, line);
    sections.place.body.append(error.element);
    return {
        root,
        destroy: watchFree(ui, root, f, (facts) => {
            key = facts?.key ?? '';
            document = facts?.owner.document ?? '';
            root.dataset.testKey = key;
            if (facts) show(facts, f, alt, sections, line);
        }),
    };
}

/** The sections, in the order they show, each with its rows. */
function sectionsOf(root: HTMLElement, f: Fields, alt: Alternative, line: Way): Sections {
    const section = (s: KitSection, ...rows: HTMLElement[]) => {
        s.body.append(...rows);
        root.append(s);
        return s;
    };
    const { anchor, x, y, width, height } = f;
    return {
        place: section(
            panelSection({ title: 'Position', test: 'in-text.position' }),
            ...[anchor, x, y, f.align, f.span].map((field) => field.element),
        ),
        size: section(
            panelSection({ title: 'Size', test: 'in-text.size' }),
            width.element,
            height.element,
            ...alt.rows,
        ),
        paint: section(
            panelSection({ title: 'Fill and stroke', test: 'in-text.paint' }),
            f.fill.element,
            f.stroke.element,
        ),
        line: section(panelSection({ title: 'Line', test: 'in-text.line' }), ...line.elements),
    };
}
