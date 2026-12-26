// Properties for an object written in text, a figure included (EDITOR_APP "Objects in text"): where
// it stands (its anchor; its place when free, its alignment and span on lines of its own), its size
// and alternative text, and its paints, each field showing the option as the object writes it, or
// empty where it writes none; a shape drawing its default outline shows that paint muted. A
// committed field writes that one option with what goes with it, one Undo step.
import { colorOf } from '../../edits/paint_values';
import { quoted } from '../../edits/string_literal';
import { alternativeText } from './alternative_text';
import { type Dimensions, dimensions, showDimensions, watchFree } from './in_text_geometry';
import { colourWell } from '../kit/colour_well';
import '../kit/colour_well_in_force';
import { make } from '../kit/dom';
import { showRead } from '../kit/field';
import { type KitSection, panelSection } from '../kit/section';
import { type KitSelectField, selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';
import { type Commit, type Marked, committer, refusal } from './field_commit';
import type { InTextFacts } from './in_text_facts';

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

/** A paint as the well shows it: a name, or `#rrggbb` for an sRGB record. */
export function shownPaint(written: string | undefined): string | null {
    if (written === undefined || written === 'none') return null;
    const rgb = colorOf(written);
    return rgb ? `#${rgb.map((c) => c.toString(16).padStart(2, '0')).join('')}` : written;
}

/** A paint the well chose, as the document writes it. */
export function writtenPaint(value: string | null): string {
    if (value === null) return 'none';
    const hex = /^#([0-9a-f]{2})([0-9a-f]{2})([0-9a-f]{2})$/i.exec(value);
    if (!hex) return value;
    const [r, g, b] = [1, 2, 3].map((k) => parseInt(hex[k]!, 16));
    return `(r: ${r}, g: ${g}, b: ${b})`;
}

type KitColourWell = ReturnType<typeof colourWell>;
type Sections = Record<'place' | 'size' | 'paint', KitSection>;
type Fields = Dimensions & {
    anchor: KitSelectField;
    fill: KitColourWell;
    stroke: KitColourWell;
    align: KitSelectField;
    span: KitSelectField;
};

/** A field's name, its label and its hook. */
type Spec<N> = { name: N; label: string; test: string };

function createFields(write: (name: keyof Fields, field: Marked, value: string) => void) {
    const paint = (o: Spec<'fill' | 'stroke'>) => {
        const well: KitColourWell = colourWell({
            label: o.label,
            kind: o.name,
            none: true,
            test: o.test,
            onChange: (value) =>
                write(o.name, { element: well, control: well }, writtenPaint(value)),
        });
        return well;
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

/** Shows the facts' values in the fields and the sections that apply. */
function show(facts: InTextFacts, f: Fields, alt: Alternative, sections: Sections) {
    const w = facts.written;
    f.anchor.setChoices(choices(facts.figure ? FIGURE_ANCHORS : ANCHORS));
    const chosen = ({ control }: KitSelectField, value: string) =>
        showRead(control, () => void (control.value = value));
    chosen(f.anchor, facts.anchor);
    f.align.element.hidden = f.span.element.hidden = !facts.apart;
    chosen(f.align, w.align ?? 'center');
    chosen(f.span, w.span ?? '');
    alt.hidden = !facts.described;
    alt.show(`${facts.owner.document}:${facts.key}`, w.alt ?? null);
    showDimensions(facts, f);
    for (const name of ['fill', 'stroke'] as const) {
        f[name].setSwatches([...facts.swatches]);
        showRead(f[name], () => void (f[name].value = shownPaint(w[name])));
        f[name].hidden = !facts[name];
    }
    f.stroke.setInForce(facts.outline);
    sections.size.hidden = !facts.size;
    sections.paint.hidden = !facts.fill && !facts.stroke;
}

export function createInTextProperties(ui: UiContext) {
    const root = make('div', 'properties');
    root.dataset.test = 'properties.in-text';
    const commit: Commit = committer(ui, 'textObjects');
    const error = refusal(make('p'));
    error.element.dataset.test = 'in-text.error';
    let key = '';
    let document = '';
    const f = createFields((name, field, value) =>
        commit(field, 'object.set-in-text', { document, key, name, value }, error),
    );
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
    const section = (s: KitSection, ...rows: HTMLElement[]) => {
        s.body.append(...rows);
        root.append(s);
        return s;
    };
    const { anchor, x, y, width, height } = f;
    const sections = {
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
            f.fill,
            f.stroke,
        ),
    };
    sections.place.body.append(error.element);
    return {
        root,
        destroy: watchFree(ui, root, f, (facts) => {
            key = facts?.key ?? '';
            document = facts?.owner.document ?? '';
            root.dataset.testKey = key;
            if (facts) show(facts, f, alt, sections);
        }),
    };
}
