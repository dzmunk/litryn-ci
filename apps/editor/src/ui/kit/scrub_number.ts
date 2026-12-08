// A scrub number: a number field whose label scrubs the value. Dragging the label left or right
// steps the last term (Shift: ten steps, Alt: a tenth), Escape while dragging restores it, and
// releasing commits it once. The field itself keeps the number field's typing, stepping and
// refusals.
import './scrub_number.css';
import { flag } from './dom';
import { type KitNumberField, numberField } from './number_field';
import { parseQuantity, stepQuantity } from './quantity';

type ScrubOptions = Parameters<typeof numberField>[0];
/** Pixels of pointer travel per step. */
const TRAVEL = 4;

type Scrub = { startX: number; start: string; spelled: string; pointer: number };

function scrubStep(event: PointerEvent, scrub: Scrub, step: number) {
    const factor = event.shiftKey ? 10 : event.altKey ? 0.1 : 1;
    const steps = Math.trunc((event.clientX - scrub.startX) / TRAVEL);
    return stepQuantity(scrub.spelled, steps * step * factor);
}

export function scrubNumber(options: ScrubOptions): KitNumberField {
    const field = numberField(options);
    const label = field.label;
    label.classList.add('kit-scrub-number');
    label.title = `Drag to change ${options.label}`;
    const units = options.units ?? (options.unit ? [options.unit] : []);
    let scrub: Scrub | null = null;
    // Escape anywhere during a drag restores the value: focus stays where it was.
    const escape = (event: KeyboardEvent) => {
        if (event.key !== 'Escape') return;
        event.preventDefault();
        event.stopPropagation();
        end(false);
    };
    const end = (commit: boolean) => {
        if (!scrub) return;
        const { start, pointer } = scrub;
        scrub = null;
        document.removeEventListener('keydown', escape, true);
        flag(field.element, 'scrubbing', false);
        if (label.hasPointerCapture(pointer)) label.releasePointerCapture(pointer);
        if (!commit) field.control.value = start;
        else field.control.dispatchEvent(new Event('change'));
    };
    label.addEventListener('pointerdown', (event) => {
        const spelled = parseQuantity(field.control.value || '0', units);
        if (event.button !== 0 || field.control.disabled || spelled === null) return;
        event.preventDefault();
        label.setPointerCapture(event.pointerId);
        scrub = {
            startX: event.clientX,
            start: field.control.value,
            spelled,
            pointer: event.pointerId,
        };
        flag(field.element, 'scrubbing', true);
        document.addEventListener('keydown', escape, true);
    });
    label.addEventListener('pointermove', (event) => {
        if (scrub) field.control.value = scrubStep(event, scrub, options.step ?? 1);
    });
    label.addEventListener('pointerup', () => end(true));
    label.addEventListener('pointercancel', () => end(false));
    return field;
}
