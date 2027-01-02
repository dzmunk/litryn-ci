// The Ask dialog for an insert (a link's address, a table's columns and rows, a formula).
// Enter or the action button answers. Escape or Close cancels, writing nothing. The keyboard
// goes back to where it was. A refusal comes back to the field with the person's entries.
import { invalidCount, tableCounts } from '../../edits/table_size';
import { say } from '../../messages/say';
import type { Ask } from '../../state/events';
import { button } from '../kit/button';
import { dialog } from '../kit/dialog';
import { textField } from '../kit/field';
import { numberField } from '../kit/number_field';

/** Why there is no answer yet: a field stands empty. */
const incomplete = (ask: Ask) =>
    ('columns' in ask ? ask.columns && ask.rows : ask.value) ? '' : say('dialogs.ask-empty');

function questions(changed: () => void) {
    const field = textField({ label: 'Value', test: 'ask.value' });
    // The command checks typed entries. Keep even a non-number for the person to correct.
    const options = { anyEntry: true, onCommit: changed };
    const columns = numberField({
        ...options,
        label: 'Columns',
        test: 'ask.columns',
        count: tableCounts.columns,
    });
    const rows = numberField({
        ...options,
        label: 'Rows',
        test: 'ask.rows',
        count: tableCounts.rows,
    });
    const fields = [field, columns, rows];
    return {
        fields,
        read(ask: Ask): Ask {
            if ('columns' in ask)
                return {
                    ...ask,
                    columns: columns.control.value.trim(),
                    rows: rows.control.value.trim(),
                };
            const text = field.control.value;
            return { ...ask, value: ask.literal ? text : text.trim() };
        },
        show(ask: Ask, refused: string | null) {
            field.element.hidden = 'columns' in ask;
            columns.element.hidden = rows.element.hidden = 'value' in ask;
            let focus = field.control;
            if ('columns' in ask) {
                columns.value = ask.columns;
                rows.value = ask.rows;
                const correct = invalidCount(ask.columns, ask.rows) === 'rows' ? rows : columns;
                correct.setError(refused);
                focus = correct.control;
            } else {
                field.label.textContent = ask.label;
                field.control.value = ask.value;
                field.setError(refused);
            }
            return focus;
        },
    };
}

export function createAskValue() {
    let ask: Ask | null = null;
    const inputs = questions(changed);
    const answer = async () => {
        if (!ask || action.disabled) return;
        const current = inputs.read(ask);
        ask = null;
        frame.close();
        const refused = await ('columns' in current
            ? current.choose(current.columns, current.rows)
            : current.choose(current.value));
        if (refused && !ask) open(current, refused);
    };
    function changed() {
        if (!ask) return;
        action.setDisabled(incomplete(inputs.read(ask)));
        for (const field of inputs.fields) field.setError(null);
    }
    for (const { control } of inputs.fields) {
        control.addEventListener('keydown', (event) => {
            if (event.key !== 'Enter' || event.isComposing) return;
            event.preventDefault();
            void answer();
        });
        control.addEventListener('input', changed);
    }
    const action = button({
        label: 'Insert',
        variant: 'primary',
        test: 'ask.confirm',
        onClick: () => void answer(),
    });
    const frame = dialog({
        title: 'Insert',
        test: 'ask.dialog',
        closeTest: 'ask.close',
        body: inputs.fields.map((field) => field.element),
        actions: [action],
        onClose: () => {
            ask = null;
        },
    });
    const open = (next: Ask, refused: string | null = null) => {
        ask = next;
        frame.element.querySelector('.kit-dialog__title')!.textContent = next.title;
        const focus = inputs.show(next, refused);
        action.querySelector('.kit-button__label')!.textContent = next.action;
        action.setDisabled(incomplete(inputs.read(next)));
        frame.open();
        focus.focus();
        focus.select();
    };
    return { root: frame.element, open };
}
