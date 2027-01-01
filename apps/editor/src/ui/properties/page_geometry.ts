// A page object's four length fields share their reading and admission rules wherever shown.
import type { UiContext } from '../shell/context';
import { readEnd } from '../../edits/line_way';
import { say } from '../../messages/say';
import { pairRow } from './field_commit';
import { type Build, length } from './field_rows';
import type { GraphicFacts } from './graphic_facts';
import type { ImageFacts } from './image_facts';
import type { FrameFacts } from './object_facts';

export type Placement = FrameFacts | GraphicFacts | ImageFacts;
export type LengthFields<F> = Pick<Build<F>, 'bound' | 'write'>;
type Axis = 'x' | 'y' | 'width' | 'height';
type Hooks = Record<Axis, { test: string }>;

/** What gives the object a length that is not its own to set; '' for one that is. */
function given(facts: Placement, name: Axis) {
    if (facts.kind === 'graphic') {
        const end = name === 'x' || name === 'y' ? facts.way?.from : facts.way?.to;
        if (end) return say('properties.line-tied', { object: readEnd(end).object });
        return facts.sized ? '' : say('properties.size-by-outline');
    }
    if (facts.kind !== 'frame' || name === 'x') return '';
    if (facts.shaped && name !== 'y') return say('properties.size-by-shape');
    const { grow, wide } = facts;
    if (wide && name === 'width') return say('publishing.width-fits');
    const fits = name === 'height' ? grow : name === 'y' && grow === 'up' ? grow : null;
    return fits ? say('publishing.height-grows', { direction: fits }) : '';
}

export function positionFields<F extends Placement>(b: LengthFields<F>, hooks: Hooks) {
    const at = (name: Axis, label: string) =>
        length(b, name, { label, ...hooks[name], lead: label[0]! }, (f) => ({
            value: f.lengths[name],
            off: given(f, name),
        }));
    return [at('x', 'X'), at('y', 'Y'), at('width', 'Width'), at('height', 'Height')] as const;
}

export function positionRows<F extends Placement>(b: LengthFields<F>, hooks: Hooks) {
    const [x, y, w, h] = positionFields(b, hooks);
    return [pairRow(x, y), pairRow(w, h)];
}

// A drag may change the displayed text only. Keep the committed value for
// Escape and for a refusal, and leave the field under the user's hand alone.
export function watchPosition<F extends Placement>(
    ui: UiContext,
    b: LengthFields<F>,
    current: () => F | null,
    stop: () => void,
) {
    const off = ui.events.on('placement-preview', (preview) => {
        const facts = current();
        const { session, publication } = ui.store.get();
        if (
            !facts ||
            facts.key !== preview.key ||
            facts.document !== session.document ||
            preview.publication !== `${session.document}:${session.revision}:${publication.id}`
        )
            return;
        for (const { name, field, show } of b.bound) {
            if (name !== 'x' && name !== 'y' && name !== 'width' && name !== 'height') continue;
            const input = field.control;
            if (
                !(input instanceof HTMLInputElement) ||
                input === document.activeElement ||
                input.disabled
            )
                continue;
            // Only a value the move changed is written: each one written is laid out again.
            const value = preview.lengths?.[name] ?? show(facts).value;
            if (input.value !== value) input.value = value;
        }
    });
    ui.events.emit('placement-preview-ready');
    return () => {
        off();
        stop();
    };
}
