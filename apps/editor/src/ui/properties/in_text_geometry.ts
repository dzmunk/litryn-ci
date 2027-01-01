// Authored position and size share one reading and drag preview in both editing surfaces.
import type { FreePreview } from '../../state/events';
import { draggedLength, typedUnit } from '../../edits/pages';
import type { KitNumberField } from '../kit/number_field';
import type { UiContext } from '../shell/context';
import { showValue } from './field_commit';
import { type InTextFacts, inTextReading, sameInText } from './in_text_facts';
import { lengthField, widthField } from './length_field';

export const axes = ['x', 'y', 'width', 'height'] as const;
type Axis = (typeof axes)[number];
export type Dimensions = Record<Axis, KitNumberField>;

export function dimensions(
    write: (name: Axis, field: KitNumberField, value: string) => void,
    hooks: Record<Axis, { test: string }>,
) {
    const length = (name: Axis, label: string) => {
        const field: KitNumberField = (name === 'width' ? widthField : lengthField)(
            { label, ...hooks[name], onCommit: (value) => write(name, field, value) },
            () => axes.map((axis) => fields[axis].value),
        );
        return field;
    };
    const fields: Dimensions = {
        x: length('x', 'X'),
        y: length('y', 'Y'),
        width: length('width', 'Width'),
        height: length('height', 'Height'),
    };
    return fields;
}

export function showDimensions(facts: InTextFacts, fields: Dimensions) {
    for (const name of axes) showValue(fields[name], facts.written[name] ?? '');
    fields.x.element.hidden = fields.y.element.hidden = !facts.place;
    fields.width.element.hidden = fields.height.element.hidden = !facts.size;
}

// A preview is presentation only. The fields keep their committed values, and
// the session re-reads the exact authored options after a move.
export function watchFree(
    ui: UiContext,
    root: HTMLElement,
    fields: Dimensions,
    render: (facts: InTextFacts | null) => void,
) {
    let last: InTextFacts | null = null;
    let preview: FreePreview | null = null;
    // While the object's next reading is on its way, the part stands as it is and in use: a field
    // keeps the keyboard and what is typed in it, and a write names the object and document shown,
    // which the session checks (object.set-in-text). Read, its facts show, a field being typed in
    // keeping its text (showValue); a reading without the object closes the part, then.
    let held = false;
    const paint = () => paintFree(last, preview, fields);
    const stop = ui.events.on('free-preview', (p) => {
        preview = p;
        if (!held) paint();
        if (!p.delta) preview = null;
    });
    ui.events.emit('free-preview-ready');
    const unwatch = ui.store.watch(
        inTextReading,
        ({ facts, waiting, document }) => {
            held = !!last && last.owner.document === document && waiting === last.key;
            if (held) return;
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

function paintFree(last: InTextFacts | null, preview: FreePreview | null, fields: Dimensions) {
    if (
        !last ||
        preview?.key !== last.key ||
        preview.document !== last.owner.document ||
        preview.revision !== last.owner.revision
    )
        return;
    const { written } = last;
    const unit = axes.map((name) => typedUnit(written[name] ?? '')).find((own) => own);
    for (const name of axes) {
        const field = fields[name];
        if (field.control !== document.activeElement)
            field.control.value = draggedLength(written[name], preview.delta?.[name] ?? 0, unit);
    }
}
