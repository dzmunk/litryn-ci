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

/* A select whose options a render rebuilds: rebuilding resets it to its first option, which
 * writeField would take for the user's draft and keep. keepChoice keeps the value it showed across
 * the rebuild when the new options still offer it. */
export function keepChoice(
    select: { value: string; options?: ArrayLike<{ value: string }> },
    rebuild: () => void,
): void {
    const kept = select.value;
    rebuild();
    // A field with no option list (a test's stand-in) keeps its value as it is.
    if (select.options && Array.from(select.options).some((o) => o.value === kept))
        select.value = kept;
}

/* Forgets what was written, so the next render replaces these fields (an Apply, a Cancel). */
export function clearDrafts(fields: Iterable<DraftField>): void {
    for (const field of fields) written.delete(field);
}

/* Every form field under root, for clearDrafts after a form's Apply. */
export function formFields(root: ParentNode): DraftField[] {
    return [...root.querySelectorAll<HTMLInputElement>('input, select, textarea')];
}

/* A form whose fields are rebuilt on each render (one row per item) carries its drafts across:
 * carryDrafts reads the old fields by key before they go, writeRebuilt fills a new one. */
type CarriedDraft = Written & { text: string; focused: boolean; start: number; end: number };

type TextField = DraftField & {
    selectionStart?: number | null;
    selectionEnd?: number | null;
    focus?: () => void;
    setSelectionRange?: (start: number, end: number) => void;
};

export function carryDrafts(fields: Iterable<[string, TextField]>): Map<string, CarriedDraft> {
    const carried = new Map<string, CarriedDraft>();
    for (const [key, field] of fields) {
        const last = written.get(field);
        const inField = focused(field);
        if (last && keepsDraft(last, last.owner, last.value, current(field), inField))
            carried.set(key, {
                ...last,
                text: field.value,
                focused: inField,
                start: field.selectionStart ?? field.value.length,
                end: field.selectionEnd ?? field.value.length,
            });
    }
    return carried;
}

/* Writes value, rendered for owner, into a new field standing for the old one under key, keeping
 * that one's draft where writeField would have. Returns a function that gives the field its focus
 * and selection back, to call once it is in the document, or null. */
export function writeRebuilt(
    field: TextField,
    key: string,
    owner: string,
    value: string,
    carried: Map<string, CarriedDraft>,
): (() => void) | null {
    field.value = value;
    written.set(field, { owner, value });
    const draft = carried.get(key);
    if (!draft || draft.owner !== owner || draft.value !== value) return null;
    field.value = draft.text;
    if (!draft.focused) return null;
    return () => {
        field.focus?.();
        field.setSelectionRange?.(draft.start, draft.end);
    };
}

/** Gives `select` the options `entries` (value, label), replacing them only when they differ:
 * a render that offers the same choices touches none. Its value is kept where still offered. */
export function offer(select: HTMLSelectElement, entries: readonly (readonly [string, string])[]) {
    const now = Array.from(select.options);
    if (
        now.length === entries.length &&
        now.every((o, i) => o.value === entries[i]![0] && o.textContent === entries[i]![1])
    )
        return;
    keepChoice(select, () =>
        select.replaceChildren(
            ...entries.map(([value, label]) =>
                Object.assign(document.createElement('option'), { value, textContent: label }),
            ),
        ),
    );
}
