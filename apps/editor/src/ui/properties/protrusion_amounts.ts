// Protrusion amounts (LANGUAGE §6 `protrusion-amounts`): a row per entry, its characters and how
// far they hang at a line's left and right edges, in percent of their advance; Add appends a row
// and each row's remove button removes it. The field's value is the list as Source writes it; a
// complete row commits the whole list (Enter or leaving a box), one Undo step, an emptied list
// writes `[]`. A list written otherwise than entries of its own (a shared value, a computation)
// is shown as written, for Source to edit.
import { say } from '../../messages/say';
import type { AmountEntry } from '../../protocol';
import { amountRatio, readAmounts, spellAmounts } from '../../edits/protrusion_amounts';
import { bar } from '../kit/barred';
import { button } from '../kit/button';
import { type Hooked, flag, make } from '../kit/dom';
import { type KitField, type KitTextField, fieldShell } from '../kit/field';
import { pointed } from '../kit/quantity';

type Row = { element: HTMLElement; characters: HTMLInputElement; sides: HTMLInputElement[] };

const SIDES = ['Left', 'Right'] as const;

/** A row's boxes as typed: its entry, null while it is incomplete, or a refusal. */
function rowEntry(row: Row): AmountEntry | null | string {
    const characters = row.characters.value;
    const [left, right] = row.sides.map((box) => pointed(box.value).trim());
    if (!characters && !left && !right) return null;
    const sides = [left, right].map((typed) => (typed ? amountRatio(typed) : undefined));
    if (sides.some((side) => side === null)) return say('edits.protrusion-amounts');
    if (!characters || (sides[0] === undefined && sides[1] === undefined)) return null;
    return {
        characters,
        ...(sides[0] ? { left: sides[0] } : {}),
        ...(sides[1] ? { right: sides[1] } : {}),
    };
}

/** The rows' entries, a refusal, or null while a row being typed lacks its characters or a side;
 * an empty row writes nothing. */
function listEntries(list: readonly Row[]): AmountEntry[] | string | null {
    const entries: AmountEntry[] = [];
    for (const row of list) {
        const entry = rowEntry(row);
        if (typeof entry === 'string') return entry;
        if (entry === null && (row.characters.value || row.sides.some((b) => b.value.trim())))
            return null;
        if (entry) entries.push(entry);
    }
    return entries;
}

/** One box of a row, committing on change and Enter. */
function amountBox(label: string, placeholder: string, commit: () => void) {
    const input = make('input', 'kit-field__input');
    input.setAttribute('aria-label', label);
    input.placeholder = placeholder;
    input.autocomplete = 'off';
    input.spellcheck = false;
    input.addEventListener('change', commit);
    input.addEventListener('keydown', (event) => {
        if (event.key === 'Enter') commit();
    });
    return input;
}

/** Row `n`: an entry's characters and its sides in percent, and its remove button. */
function amountRow(
    n: number,
    entry: AmountEntry | undefined,
    barred: string,
    commit: () => void,
    remove: (row: Row) => void,
): Row {
    const row: Row = {
        element: make('div', 'properties__amount'),
        characters: amountBox(`Characters ${n}`, '.,', commit),
        sides: SIDES.map((side) => amountBox(`${side} hang ${n} (%)`, side, commit)),
    };
    row.characters.value = entry?.characters ?? '';
    row.sides[0]!.value = entry?.left?.replace(/%$/, '') ?? '';
    row.sides[1]!.value = entry?.right?.replace(/%$/, '') ?? '';
    for (const input of [row.characters, ...row.sides]) bar(input, barred);
    const removal = button({
        label: `Remove characters ${n}`,
        icon: 'x',
        iconOnly: true,
        variant: 'quiet',
        disabled: barred,
        onClick: () => remove(row),
    });
    row.element.append(row.characters, ...row.sides, removal);
    return row;
}

/** The field as a text field: its value the list as written, read from the rows' list; setting
 * it shows the rows again unless one is being typed in. */
function surface(
    field: KitField<HTMLInputElement>,
    rows: HTMLElement,
    list: { committed(): string; show(value: string): void; bar(why: string): void },
): KitTextField {
    field.setDisabled = (why) => {
        list.bar(why);
        bar(field.control, why, field.element);
        list.show(list.committed());
    };
    field.setMixed = (mixed) => {
        flag(field.element, 'mixed', mixed);
        if (mixed) list.show('');
    };
    return Object.defineProperty(field, 'value', {
        get: list.committed,
        set: (value: string) => {
            if (value !== list.committed() && !rows.contains(document.activeElement))
                list.show(value);
        },
    }) as KitTextField;
}

export function amountsField(
    options: Hooked & { label: string; onCommit: (value: string) => void },
): KitTextField {
    // The value as Source writes it in a hidden control; the rows are what is edited.
    const control = make('input');
    control.type = 'hidden';
    const field = fieldShell(options.label, control, options.test);
    const rows = make('div', 'properties__amounts');
    rows.setAttribute('role', 'group');
    rows.setAttribute('aria-labelledby', (field.label.id = `${control.id}-label`));
    const written = make('p', 'properties__note');
    const list: Row[] = [];
    let committed = '';
    let barred = '';
    const commit = () => {
        const entries = listEntries(list);
        field.setError(typeof entries === 'string' ? entries : null);
        if (entries === null || typeof entries === 'string') return;
        const value = spellAmounts(entries);
        if (value === (committed || '[]')) return;
        committed = control.value = value;
        options.onCommit(value);
    };
    const remove = (row: Row) => {
        list.splice(list.indexOf(row), 1);
        row.element.remove();
        commit();
    };
    const addRow = (entry?: AmountEntry) => {
        const row = amountRow(list.length + 1, entry, barred, commit, remove);
        list.push(row);
        rows.append(row.element);
        return row;
    };
    const add = button({
        label: 'Add Characters',
        variant: 'quiet',
        onClick: () => addRow().characters.focus(),
    });
    const body = make('div', 'properties__amounts-body');
    body.append(written, rows, add);
    field.row.append(body);
    const show = (value: string) => {
        committed = control.value = value;
        const entries = readAmounts(value || '[]');
        written.hidden = entries !== null;
        const elsewhere = entries === null ? say('edits.amounts-in-source', { value }) : '';
        written.textContent = elsewhere;
        list.splice(0).forEach((row) => row.element.remove());
        for (const entry of entries ?? []) addRow(entry);
        add.setDisabled(barred || elsewhere);
        field.setError(null);
    };
    show('');
    return surface(field, rows, {
        committed: () => committed,
        show,
        bar: (why) => void (barred = why),
    });
}
