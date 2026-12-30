/* Inspector forms keep the user's draft across renders. A render rewrites every field from the
 * current graph, and a background publication may render between a keystroke and Apply; written
 * naively, it would undo what was typed. So each field remembers what a render last wrote into
 * it and for which object (its owner): a field the user has edited since, or is typing in, keeps
 * its text while the owner and the value written under it are unchanged. Another object, or a
 * changed value (an Apply that took, an Undo, an edit in Source), replaces it; clearDrafts drops
 * the memory so the next render writes whatever it has. */

type DraftField = {
    value: string;
    type?: string;
    checked?: boolean;
};

type Written = { owner: string; value: string };

const written = new WeakMap<DraftField, Written>();

const toggled = (field: DraftField) => field.type === 'checkbox' || field.type === 'radio';
const current = (field: DraftField) => (toggled(field) ? String(field.checked) : field.value);
const focused = (field: DraftField) =>
    typeof document !== 'undefined' && document.activeElement === (field as unknown);

/* Whether a render must leave the field's text: the same owner and written value as last time,
 * and the user has changed the field since or is in it. */
export function keepsDraft(
    last: Written | undefined,
    owner: string,
    value: string,
    now: string,
    inField: boolean,
): boolean {
    if (!last || last.owner !== owner || last.value !== value) return false;
    return inField || now !== last.value;
}

/* Writes value, rendered for owner, into the field unless the user's draft is kept there.
 * Returns whether it wrote. A checkbox or radio takes 'true' or 'false'. */
export function writeField(field: DraftField, owner: string, value: string): boolean {
    if (keepsDraft(written.get(field), owner, value, current(field), focused(field))) return false;
    if (toggled(field)) field.checked = value === 'true';
    else field.value = value;
    written.set(field, { owner, value });
    return true;
}

/* writeField for a checkbox's state. */
export function writeChecked(field: DraftField, owner: string, checked: boolean): boolean {
    return writeField(field, owner, String(checked));
}

/* Whether the field holds a draft: text the user changed since the last render wrote it. */
export function hasDraft(field: DraftField): boolean {
    const last = written.get(field);
    return !!last && current(field) !== last.value;
}

/* Forgets what was written, so the next render replaces these fields (an Apply, a Cancel). */
export function clearDrafts(fields: Iterable<DraftField>): void {
    for (const field of fields) written.delete(field);
}

/* Every form field under root, for clearDrafts after a form's Apply. */
function formFields(root: ParentNode): DraftField[] {
    return [...root.querySelectorAll<HTMLInputElement>('input, select, textarea')];
}

/* A form's Apply, anywhere under `root`, ends its drafts: the next render writes what the
 * publication then holds. */
export function clearDraftsOnApply(root: Document): void {
    root.addEventListener(
        'submit',
        (event) => {
            if (event.target instanceof HTMLFormElement) clearDrafts(formFields(event.target));
        },
        true,
    );
}
