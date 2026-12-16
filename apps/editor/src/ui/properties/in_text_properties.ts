// Properties for an object written in text (EDITOR_APP "Objects in text"): where it stands (its
// anchor; its place when free), its size, its paints and its wrap, each field showing the option
// as the object writes it, or empty where it writes none; a shape drawing its default outline shows
// that paint muted. A committed field writes that one option,
// one Undo step; a new anchor converts the options the old one read and the new one does not.
import { colorOf } from '../../edits/paint_values';
import type { FreePreview } from '../../state/events';
import { displacedLength, LENGTH_UNITS } from '../../edits/pages';
import { colourWell } from '../kit/colour_well';
import '../kit/colour_well_in_force';
import { make } from '../kit/dom';
import { textField, type KitTextField } from '../kit/field';
import { type KitNumberField, numberField } from '../kit/number_field';
import { type KitSection, panelSection } from '../kit/section';
import { type KitSelectField, selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';
import { type Commit, type Marked, committer, refusal, showValue } from './field_commit';
import { type InTextFacts, inTextReading, sameInText } from './in_text_facts';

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
const WRAPS = [
    ['', 'As its style says'],
    ['none', 'None'],
    ['bounds', 'Around its box'],
    ['jump', 'Jump'],
    ['jump-column', 'Jump to next column'],
    ['outline', 'Around its outline'],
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
type Fields = {
    anchor: KitSelectField;
    x: KitNumberField;
    y: KitNumberField;
    width: KitNumberField;
    height: KitNumberField;
    fill: KitColourWell;
    stroke: KitColourWell;
    wrap: KitSelectField;
    align: KitSelectField;
    span: KitSelectField;
    alt: KitTextField;
};

/** A field's name, its label and its hook. */
type Spec<N> = { name: N; label: string; test: string };

function createFields(write: (name: keyof Fields, field: Marked, value: string) => void) {
    const length = (o: Spec<'x' | 'y' | 'width' | 'height'>) => {
        const field: KitNumberField = numberField({
            label: o.label,
            unit: 'pt',
            units: LENGTH_UNITS,
            test: o.test,
            onCommit: (value) => write(o.name, field, value),
        });
        return field;
    };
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
    const select = (
        o: Spec<'anchor' | 'wrap' | 'align' | 'span'>,
        list: Parameters<typeof choices>[0],
    ) => {
        const field = selectField({
            label: o.label,
            choices: choices(list),
            test: o.test,
            onChange: (value) => write(o.name, field, value),
        });
        return field;
    };
    const alt: KitTextField = textField({
        label: 'Alternative text',
        test: 'in-text.alt',
        onCommit: (value) => write('alt', alt, value),
    });
    return {
        alt,
        align: select({ name: 'align', label: 'Align', test: 'in-text.align' }, ALIGN),
        span: select({ name: 'span', label: 'Span', test: 'in-text.span' }, SPAN),
        anchor: select({ name: 'anchor', label: 'Anchor', test: 'in-text.anchor' }, ANCHORS),
        x: length({ name: 'x', label: 'X', test: 'in-text.x' }),
        y: length({ name: 'y', label: 'Y', test: 'in-text.y' }),
        width: length({ name: 'width', label: 'Width', test: 'in-text.width' }),
        height: length({ name: 'height', label: 'Height', test: 'in-text.height' }),
        fill: paint({ name: 'fill', label: 'Fill', test: 'in-text.fill' }),
        stroke: paint({ name: 'stroke', label: 'Stroke', test: 'in-text.stroke' }),
        wrap: select({ name: 'wrap', label: 'Wrap', test: 'in-text.wrap' }, WRAPS),
    } satisfies Fields;
}

/** Shows the facts' values in the fields and the sections that apply. */
function show(facts: InTextFacts, f: Fields, sections: Record<string, KitSection>) {
    const w = facts.written;
    f.anchor.setChoices(choices(facts.figure ? FIGURE_ANCHORS : ANCHORS));
    f.anchor.control.value = facts.anchor;
    f.align.element.hidden = f.span.element.hidden = f.alt.element.hidden = !facts.figure;
    if (facts.figure) {
        f.align.control.value = w.align ?? 'center';
        f.span.control.value = w.span ?? '';
        showValue(f.alt, w.alt ?? '');
    }
    for (const name of ['x', 'y', 'width', 'height'] as const) showValue(f[name], w[name] ?? '');
    for (const name of ['fill', 'stroke'] as const) {
        f[name].setSwatches([...facts.swatches]);
        f[name].value = shownPaint(w[name]);
        f[name].hidden = !facts[name];
    }
    f.stroke.setInForce(facts.outline);
    f.wrap.control.value = w.wrap ?? '';
    f.x.element.hidden = f.y.element.hidden = !facts.place;
    sections.size!.hidden = !facts.size;
    sections.paint!.hidden = !facts.fill && !facts.stroke;
    sections.wrap!.hidden = !facts.wrap;
}

export function createInTextProperties(ui: UiContext) {
    const root = make('div', 'properties');
    root.dataset.test = 'properties.in-text';
    const commit: Commit = committer(ui);
    const error = refusal(make('p'));
    error.element.dataset.test = 'in-text.error';
    let key = '';
    const f = createFields((name, field, value) =>
        commit(field, 'object.set-in-text', { key, name, value }, error),
    );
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
            f.alt.element,
        ),
        paint: section(
            panelSection({ title: 'Fill and stroke', test: 'in-text.paint' }),
            f.fill,
            f.stroke,
        ),
        wrap: section(
            panelSection({ title: 'Text wrap', test: 'in-text.wrap-section' }),
            f.wrap.element,
        ),
    };
    sections.place.body.append(error.element);
    return {
        root,
        destroy: watchFree(ui, root, f, (facts) => {
            key = facts?.key ?? '';
            root.dataset.testKey = key;
            if (facts) show(facts, f, sections);
        }),
    };
}

// A preview is presentation only. The fields keep their committed values, and
// the session re-reads the exact authored options after a move.
function watchFree(
    ui: UiContext,
    root: HTMLElement,
    fields: Fields,
    render: (facts: InTextFacts | null) => void,
) {
    let last: InTextFacts | null = null;
    let preview: FreePreview | null = null;
    const paint = () => paintFree(last, preview, fields);
    const stop = ui.events.on('free-preview', (p) => {
        preview = p;
        if (!root.inert) paint();
        if (!p.delta) preview = null;
    });
    ui.events.emit('free-preview-ready');
    const unwatch = ui.store.watch(
        inTextReading,
        ({ facts, waiting, document }) => {
            if (last && last.owner.document === document && waiting === last.key) {
                root.inert = true;
                return;
            }
            root.inert = false;
            root.hidden = !facts;
            last = facts;
            render(facts);
            paint();
        },
        (a, b) =>
            a.document === b.document && a.waiting === b.waiting && sameInText(a.facts, b.facts),
    );
    return () => {
        stop();
        unwatch();
    };
}

function paintFree(last: InTextFacts | null, preview: FreePreview | null, fields: Fields) {
    if (
        !last ||
        preview?.key !== last.key ||
        preview.document !== last.owner.document ||
        preview.revision !== last.owner.revision
    )
        return;
    for (const name of ['x', 'y', 'width', 'height'] as const) {
        const field = fields[name];
        if (field.control !== document.activeElement)
            field.control.value = displacedLength(last.written[name], preview.delta?.[name] ?? 0);
    }
}
