// How a Properties field commits: its command runs after the ones committed before it (so each
// lands on the revision the one before it made, one Undo step each), what it was given standing
// until it is written, whatever is read meanwhile, and a refusal shows in the section's alert line,
// moved under the field that failed and tied to it, the value typed giving way to the one before it.
import './properties.css';
import { make, uid } from '../kit/dom';
import { keepGiven, showRead } from '../kit/field';
import type { KitSwitch } from '../kit/switch';
import { type Read, type UiContext, showing } from '../shell/context';

/** A field that can be marked as refused. */
export interface Marked {
    readonly element: HTMLElement;
    readonly control: HTMLElement;
    /** Shows the value before the one it reported last. */
    back?(): void;
}

/** A section's refusal line (the element, with its hook), moved under whichever of its fields
 * failed. */
export function refusal(element: HTMLElement) {
    element.className = 'properties__refusal';
    element.id = uid('refusal');
    element.setAttribute('role', 'alert');
    element.hidden = true;
    let failed: Marked | null = null;
    const mark = (field: Marked | null, text: string) => {
        failed?.control.removeAttribute('aria-invalid');
        failed?.control.removeAttribute('aria-describedby');
        failed = field;
        element.textContent = text;
        element.hidden = !text;
        if (!field) return;
        field.element.after(element);
        field.control.setAttribute('aria-invalid', 'true');
        field.control.setAttribute('aria-describedby', element.id);
    };
    return {
        element,
        show: (field: Marked, text: string) => mark(field, text),
        /** Takes the refusal of `field` away, or whichever is shown. */
        clear: (field = failed) => void (field && failed === field && mark(null, '')),
    };
}
export type Refusal = ReturnType<typeof refusal>;

/** Runs each committed field's command after the ones committed before it, at once when none is
 * under way: a press on the page that leaves the field is taken after it. The section shows the
 * reading `read`; another subject chosen meanwhile, or another `part` of it, the section's own
 * choice of what it shows, shows its own values (`showing`). Done once the command is answered. */
export function committer(ui: UiContext, read: Read = 'publishing', part?: () => number) {
    const now = showing(ui, read, part);
    let last: Promise<void> | null = null;
    return (field: Marked, command: string, arg: unknown, error: Refusal) => {
        const answered = keepGiven(field.control, now);
        const run = async () => {
            const outcome = await ui.commands.run(command, arg);
            if (outcome.kind === 'refused') {
                answered(() => field.back?.());
                error.show(field, outcome.reason);
            } else {
                answered();
                error.clear(field);
            }
        };
        const mine = last ? last.then(run) : run();
        last = mine;
        return mine.finally(() => last === mine && (last = null));
    };
}
export type Commit = ReturnType<typeof committer>;

/** A field's value from the model, unless one it was given stands over it (`showRead`). */
export const showValue = (field: { control: HTMLElement; value: string }, value: string) =>
    showRead(field.control, () => void (field.value = value));

/** A button that is marked itself when its change is refused. */
export function marked<B extends HTMLButtonElement>(b: B, run: (self: Marked) => void): B {
    b.addEventListener('click', () => run({ element: b, control: b }));
    return b;
}

/** A switch just turned `on` or off, as the field it changes: a refused change turns it back. */
export const turned = (s: KitSwitch, on: boolean): Marked => ({
    element: s,
    control: s,
    back: () => void (s.checked = !on),
});

/** Buttons in one row. */
export function buttonRow(...buttons: HTMLButtonElement[]) {
    const row = make('div', 'properties__actions');
    row.append(...buttons);
    return row;
}

/** Two fields on one row. */
export function pairRow(first: HTMLElement, second: HTMLElement) {
    const row = make('div', 'properties__pair');
    row.append(first, second);
    return row;
}

/** A section's renderer whose last reading stands while the next is read: no facts for the
 * document last shown, its graph not refused, leave the section as it is (its rows, values and
 * height, so nothing moves or goes under the person, and the panel does not scroll); facts, another
 * document or a refusal replace it. */
export function keepLastReading<T>(ui: UiContext, render: (facts: T | null) => void) {
    let shown: string | null = null;
    return (facts: T | null) => {
        const { session, model } = ui.store.get();
        const read = model.publishing;
        const refused = read?.key.document === session.document && read.graph.outcome !== 0;
        if (!facts && !refused && shown !== null && shown === session.document) return;
        shown = facts ? session.document : null;
        render(facts);
    };
}
