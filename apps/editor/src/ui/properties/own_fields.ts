// The options Properties for text writes on the caret's paragraph beside its composition fields
// (LANGUAGE §6): Character (its text properties), Paragraph's lengths, counts and choices, Keeps
// and breaks, Composition's hyphenation limits and Paragraph box (fill, its stroke and its rules
// above and below with their widths, corner, inset by side and width). Each is the Edit Style dialog's
// field of the same name, with a provenance mark whose Reset removes what the paragraph writes.
import type { StyleField } from '../../edits/style_fields';
import { checkField } from '../kit/check_field';
import { textField } from '../kit/field';
import { selectField } from '../kit/select_field';
import { insetSides } from './inset_sides';
import { type Bound, type FieldActions, binder } from './paragraph_fields';
import { OWN_FIELDS } from './paragraph_written';

/** A field's control: a choice when chosen, any other when committed. */
function control(spec: StyleField, commit: (value: string) => void) {
    if (spec.kind === 'check')
        return checkField({ label: spec.label, test: 'paragraph.field', onChange: commit });
    if (spec.choices) {
        // Empty while nothing writes it: the document's or the engine's value applies.
        const field = selectField({
            label: spec.label,
            test: 'paragraph.field',
            choices: [{ value: '', label: '' }, ...spec.choices],
            onChange: commit,
        });
        field.control.options[0]!.disabled = true;
        return field;
    }
    return textField({
        label: spec.label,
        test: 'paragraph.field',
        placeholder: spec.placeholder,
        onCommit: commit,
    });
}

/** The fields of `section`, each bound with its mark; the inset's, one at a time by its side. */
export function ownFields(section: string, actions: FieldActions, bound: Bound[]) {
    const add = binder(actions, bound);
    const sides = insetSides({ test: 'paragraph.inset-side' });
    return OWN_FIELDS.filter((spec) => spec.section === section).map((spec) => {
        const field = add(spec.name, spec.label, (commit) => control(spec, commit));
        field.element.dataset.testKey = spec.name;
        sides.add(spec.name, field);
        return field.element;
    });
}
