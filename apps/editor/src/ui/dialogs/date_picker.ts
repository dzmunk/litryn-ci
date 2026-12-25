// The Date dialog (Insert › Date…, LANGUAGE "\today"): the formats a date can take, each shown as
// it prints today in the text's language, and whether it updates. Off, the default, writes the
// date as text; on writes `\today`, which prints the date the document is opened on. Enter, a
// double click or Insert writes the chosen one; the command that opened it writes the edit.
import type { DatePick } from '../../state/events';
import { button } from '../kit/button';
import { checkField } from '../kit/check_field';
import { dialog } from '../kit/dialog';
import { list } from '../kit/list';

interface DatePicker {
    readonly root: HTMLDialogElement;
    open(pick: DatePick): void;
}

export function createDatePicker(): DatePicker {
    let pick: DatePick | null = null;
    const insert = () => {
        if (!pick || formats.selected === null) return;
        frame.close();
        pick.choose(Number(formats.selected), update.control.checked);
    };
    const formats = list({
        label: 'Formats',
        test: 'date.formats',
        rowTest: 'date.format',
        onSelect: () => (chosen.disabled = formats.selected === null),
        onOpen: insert,
    });
    const update = checkField({ label: 'Update when the document opens', test: 'date.update' });
    const chosen = button({
        label: 'Insert',
        variant: 'primary',
        test: 'date.insert',
        onClick: insert,
    });
    const frame = dialog({
        title: 'Date',
        test: 'date.dialog',
        closeTest: 'date.close',
        body: [formats, update.element],
        actions: [chosen],
    });
    return {
        root: frame.element,
        open(next) {
            pick = next;
            formats.setRows(next.rows.map((text, i) => ({ key: String(i), label: text })));
            formats.selected = '0';
            chosen.disabled = false;
            update.control.checked = false;
            frame.open();
            formats.focus();
        },
    };
}
