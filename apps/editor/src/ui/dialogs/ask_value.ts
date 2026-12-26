// The Ask dialog: the one value an insert needs before it is made (Insert › Link…'s address,
// Table…'s columns and rows, a figure's label), asked in the editor's own dialog, never the
// browser's prompt. Enter or the action button answers; Escape or Close cancels, writing nothing.
// The keyboard goes back to where it was, the page's caret, which the command's edit then moves.
import type { AskValue } from '../../state/events';
import { button } from '../kit/button';
import { dialog } from '../kit/dialog';
import { textField } from '../kit/field';

export function createAskValue() {
    let ask: AskValue | null = null;
    const answer = () => {
        if (!ask || !field.control.value.trim()) return;
        const current = ask;
        ask = null;
        const value = field.control.value.trim();
        frame.close();
        current.choose(value);
    };
    const field = textField({ label: 'Value', test: 'ask.value' });
    field.control.addEventListener('keydown', (event) => {
        if (event.key !== 'Enter' || event.isComposing) return;
        event.preventDefault();
        answer();
    });
    field.control.addEventListener('input', () => {
        action.disabled = !field.control.value.trim();
    });
    const action = button({
        label: 'Insert',
        variant: 'primary',
        test: 'ask.confirm',
        onClick: answer,
    });
    const frame = dialog({
        title: 'Insert',
        test: 'ask.dialog',
        closeTest: 'ask.close',
        body: [field.element],
        actions: [action],
        onClose: () => {
            ask = null;
        },
    });
    return {
        root: frame.element,
        open(next: AskValue) {
            ask = next;
            frame.element.querySelector('.kit-dialog__title')!.textContent = next.title;
            field.label.textContent = next.label;
            field.control.value = next.value;
            action.querySelector('.kit-button__label')!.textContent = next.action;
            action.disabled = !next.value.trim();
            frame.open();
            field.control.focus();
            field.control.select();
        },
    };
}
