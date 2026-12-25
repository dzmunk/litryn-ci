// Justification's Composer: the paragraph or the line composer for the story the caret's paragraph
// is in (LANGUAGE §6), written on the story through `story.set-composer`, one Undo step; a refusal
// shows on the section's line.
import { showRead } from '../kit/field';
import { selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';
import { committer, type Refusal } from './field_commit';
import type { ParagraphFacts } from './paragraph_facts';

const COMPOSERS = [
    { value: 'paragraph', label: 'Paragraph' },
    { value: 'line', label: 'Line' },
];

export function composerField(
    ui: UiContext,
    shown: () => ParagraphFacts | null,
    line: () => Refusal,
) {
    const commit = committer(ui, 'paragraph');
    const field = selectField({
        label: 'Composer',
        test: 'paragraph.composer',
        choices: COMPOSERS,
        onChange: (value) => {
            const facts = shown();
            if (facts)
                commit(field, 'story.set-composer', { value, document: facts.document }, line());
        },
    });
    return {
        element: field.element,
        show(facts: ParagraphFacts | null) {
            field.setDisabled(!facts || !!facts.blocked);
            if (!facts) return;
            showRead(field.control, () => {
                field.control.value = facts.values.composer ?? '';
                field.setMixed(facts.mixed.has('composer'));
            });
        },
    };
}
