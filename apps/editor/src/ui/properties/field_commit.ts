// How a Properties field commits: its command runs after the ones committed before it (so each
// lands on the revision the one before it made, one Undo step each), and a refusal shows in the
// section's alert line, moved under the field that failed and tied to it.
import './properties.css';
import { make, uid } from '../kit/dom';
import type { UiContext } from '../shell/context';

/** A field that can be marked as refused. */
export interface Marked {
    readonly element: HTMLElement;
    readonly control: HTMLElement;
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

/** Runs each committed field's command after the ones committed before it. */
export function committer(ui: UiContext) {
    let chain = Promise.resolve();
    return (field: Marked, command: string, arg: unknown, error: Refusal) => {
        chain = chain.then(async () => {
            const outcome = await ui.commands.run(command, arg);
            if (outcome.kind === 'refused') error.show(field, outcome.reason);
            else error.clear(field);
        });
    };
}
export type Commit = ReturnType<typeof committer>;

/** A committer for the page's own fields (Page › Page Settings): the page stays chosen. The edit's
 * publication puts back the caret the text had before Page Settings dropped it (the page's
 * relocation), which would turn Properties to Text after each field; the page is chosen again
 * instead, unless the person has placed a caret since. */
export function pageCommitter(ui: UiContext): Commit {
    const commit = committer(ui);
    return (field, command, arg, error) => {
        const { store } = ui;
        const before = store.get();
        commit(field, command, arg, error);
        if (before.selection.subject.kind !== 'nothing') return;
        const from = before.publication.id;
        // A refused field makes no publication: the watch ends after a while all the same.
        let timer = setTimeout(() => stop(), 5000),
            published = false;
        const stop = store.watch(
            (s) => `${s.publication.id}|${s.selection.subject.kind}`,
            () => {
                const now = store.get();
                if (now.publication.id === from) return;
                // A publication after the edit's: the caret it restored is put down again.
                if (now.selection.subject.kind === 'text') {
                    clearTimeout(timer);
                    stop();
                    ui.events.emit('show-document');
                } else if (!published) {
                    published = true;
                    clearTimeout(timer);
                    timer = setTimeout(() => stop(), 1000);
                }
            },
        );
    };
}

/** A text field's value from the model, unless it is being edited. */
export function showValue(
    field: { control: HTMLElement & { value: string }; value: string },
    value: string,
) {
    const editing = document.activeElement === field.control && field.control.value !== field.value;
    if (!editing) field.value = value;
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
