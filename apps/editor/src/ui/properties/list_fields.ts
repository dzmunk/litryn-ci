// The List section of Properties for text (LANGUAGE §6 "Lists", §8): with the caret in a list's
// item, the list's marker, marker gap and numbering, each as the `\list` writes it, written on
// that list (an empty field removes the option, as Reset does). A bulleted list shows Marker, a
// numbered one Numbering; both show Marker gap. Each field's mark says whether the list writes it.
import { LIST_FIELDS, listShown } from '../../edits/list_change';
import type { WrittenOption } from '../../protocol';
import { textField } from '../kit/field';
import type { Origin } from '../kit/provenance';
import { pointed } from '../kit/quantity';
import { type Bound, type FieldActions, binder } from './paragraph_fields';

/** The list round the paragraph as Properties shows it: its kind and each field's value and
 * origin, by the field's name (`list.marker`). */
export interface ListFacts {
    kind: 'bulleted' | 'numbered';
    values: Record<string, string>;
    /** Each option the list writes, exactly as written, and where its value starts. */
    written: Record<string, string>;
    starts: Record<string, number>;
    origins: Record<string, { origin: Origin; source: string }>;
}

/** The facts of a reading's list, or null when the paragraph stands in none. */
export function listFacts(list: readonly WrittenOption[] | null) {
    if (!list) return null;
    const written = new Map(list.map(([name, value]) => [name, value]));
    const at = new Map(list.map(([name, , start]) => [name, start]));
    const facts: ListFacts = {
        kind: written.get('kind')?.trim() === 'numbered' ? 'numbered' : 'bulleted',
        values: {},
        written: {},
        starts: {},
        origins: {},
    };
    for (const { name } of LIST_FIELDS) {
        const own = written.has(name);
        if (written.get(name)) facts.written[`list.${name}`] = written.get(name)!;
        if (at.get(name) !== undefined) facts.starts[`list.${name}`] = at.get(name)!;
        facts.values[`list.${name}`] = listShown(written.get(name) ?? null);
        facts.origins[`list.${name}`] = own
            ? { origin: 'overridden', source: 'this list' }
            : { origin: 'inherited', source: "the list's styles, or the default" };
    }
    return facts;
}

/** The List section's fields, each bound with its mark. */
export function listFields(actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    return LIST_FIELDS.map(({ name, label, placeholder }) => {
        const field = add(`list.${name}`, label, (commit) =>
            textField({
                label,
                test: 'paragraph.list-field',
                placeholder,
                onCommit: (typed) => commit(name === 'marker-gap' ? pointed(typed) : typed),
            }),
        );
        field.element.dataset.testKey = name;
        return field.element;
    });
}

/** Shows the fields `kind` takes: Marker for a bulleted list, Numbering for a numbered one. */
export function showListKind(bound: readonly Bound[], kind: ListFacts['kind']) {
    for (const b of bound) {
        if (b.name === 'list.marker') b.field.element.hidden = kind !== 'bulleted';
        if (b.name === 'list.numbering') b.field.element.hidden = kind !== 'numbered';
    }
}
