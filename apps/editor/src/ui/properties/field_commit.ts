// How a Properties field commits: its command runs after the ones committed before it (so each
// lands on the revision the one before it made, one Undo step each), and a refusal shows in the
// section's alert line, moved under the field that failed and tied to it, the value typed giving
// way to the one before it.
import './properties.css';
import { make, uid } from '../kit/dom';
import { typedIn } from '../kit/field';
import type { UiContext } from '../shell/context';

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
        clear: (field: Marked) => void (failed === field && mark(null, '')),
    };
}
export type Refusal = ReturnType<typeof refusal>;

/** Runs each committed field's command after the ones committed before it, at once when none is
 * under way: a press on the page that leaves the field is taken after it. */
export function committer(ui: UiContext) {
    let last: Promise<void> | null = null;
    return (field: Marked, command: string, arg: unknown, error: Refusal) => {
        const run = async () => {
            const outcome = await ui.commands.run(command, arg);
            if (outcome.kind === 'refused') {
                field.back?.();
                error.show(field, outcome.reason);
            } else error.clear(field);
        };
        const mine = last ? last.then(run) : run();
        last = mine;
        void mine.finally(() => last === mine && (last = null));
    };
}
export type Commit = ReturnType<typeof committer>;

/** A text field's value from the model, unless it is being typed in (`typedIn`). */
export function showValue(
    field: { control: HTMLElement & { value: string }; value: string },
    value: string,
) {
    if (!typedIn(field)) field.value = value;
}

/** A button that is marked itself when its change is refused. */
export function marked(b: HTMLButtonElement, run: (self: Marked) => void) {
    b.addEventListener('click', () => run({ element: b, control: b }));
    return b;
}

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
