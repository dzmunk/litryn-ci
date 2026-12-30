// The Reference dialog (Insert › Reference… and Page Reference…, LANGUAGE §8 "References"): every
// target a reference at the caret can name, narrowed by typing in Find, and what the reference
// shows: the target's label, its number, its title or its page, as its kind allows. Enter, a
// double click or Insert refers to the chosen one; the command that opened it writes the edit.
import referencePickerCss from './reference_picker.css?text';
import { say } from '../../messages/say';
import { adoptSheet } from '../kit/adopt_sheet';
import type { ReferencePick, ReferenceRow } from '../../state/events';
import { button } from '../kit/button';
import { dialog } from '../kit/dialog';
import { textField } from '../kit/field';
import { list } from '../kit/list';
import { selectField } from '../kit/select_field';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(referencePickerCss);

const SHOWN: Record<string, string> = {
    label: 'Its label (Figure 2)',
    number: 'Its number (2)',
    title: 'Its title',
    'label-title': 'Its label and title (1.3 The ford)',
    page: 'The page it is on',
};

interface ReferencePicker {
    readonly root: HTMLDialogElement;
    open(pick: ReferencePick): void;
}

/** The rows, by their index, whose kind and text hold every word typed. */
function matching(rows: readonly ReferenceRow[], typed: string) {
    const words = typed.toLowerCase().split(/\s+/).filter(Boolean);
    return rows
        .map((row, i) => ({ row, key: String(i) }))
        .filter(({ row }) =>
            words.every((w) => `${row.kind} ${row.text}`.toLowerCase().includes(w)),
        );
}

function parts(events: { offer(): void; insert(): void }) {
    const find = textField({
        label: 'Find',
        test: 'reference.find',
        placeholder: 'A number, a title or an id',
    });
    const targets = list({
        label: 'Targets',
        test: 'reference.targets',
        rowTest: 'reference.target',
        onSelect: events.offer,
        onOpen: events.insert,
    });
    targets.classList.add('reference-picker__targets');
    targets.setEmpty('Nothing matches');
    const shows = selectField({ label: 'Shows', test: 'reference.shows', choices: [] });
    const insert = button({
        label: 'Insert',
        variant: 'primary',
        test: 'reference.insert',
        onClick: events.insert,
    });
    const frame = dialog({
        title: 'Reference to…',
        test: 'reference.dialog',
        closeTest: 'reference.close',
        body: [find.element, targets, shows.element],
        actions: [insert],
    });
    return { find, targets, shows, insert, frame };
}

type Parts = ReturnType<typeof parts>;
interface Picker {
    parts: Parts;
    pick: ReferencePick | null;
    /** What the person last chose to show, kept where the next target can show it. */
    wanted: string;
}

/** What the chosen target's reference may show, keeping the person's choice where it can. */
function offer(p: Picker) {
    const { targets, shows, insert } = p.parts;
    const row = targets.selected === null ? null : p.pick?.rows[Number(targets.selected)];
    const why = row ? '' : say('find.choose-target');
    insert.setDisabled(why);
    shows.setDisabled(why);
    if (!row) return;
    shows.setChoices(row.shows.map((s) => ({ value: s, label: SHOWN[s] ?? s })));
    shows.control.value = row.shows.includes(p.wanted) ? p.wanted : row.shows[0]!;
}

/** Lists the targets Find matches, keeping the chosen one when it still matches. */
function filter(p: Picker) {
    if (!p.pick) return;
    const { find, targets } = p.parts;
    const rows = matching(p.pick.rows, find.control.value);
    const kept = rows.some((r) => r.key === targets.selected);
    targets.setRows(rows.map(({ row, key }) => ({ key, label: row.text, detail: row.kind })));
    if (!kept) targets.selected = rows[0]?.key ?? null;
    offer(p);
}

function insert(p: Picker) {
    const { targets, shows, frame } = p.parts;
    const index = Number(targets.selected);
    const chosen = p.pick;
    if (!chosen || targets.selected === null || !chosen.rows[index]) return;
    frame.close();
    chosen.choose(index, shows.control.value);
}

export function createReferencePicker(): ReferencePicker {
    const p: Picker = {
        pick: null,
        wanted: 'label',
        parts: parts({ offer: () => offer(p), insert: () => insert(p) }),
    };
    const { find, targets, shows, frame } = p.parts;
    shows.control.addEventListener('change', () => (p.wanted = shows.control.value));
    find.control.addEventListener('input', () => filter(p));
    // Down from Find goes to the list; Enter there refers to the target chosen.
    find.control.addEventListener('keydown', (event) => {
        if (event.key === 'ArrowDown') {
            event.preventDefault();
            targets.focus();
        } else if (event.key === 'Enter') {
            event.preventDefault();
            insert(p);
        }
    });
    return {
        root: frame.element,
        open(pick) {
            p.pick = pick;
            p.wanted = pick.shown;
            find.control.value = '';
            targets.selected = null;
            filter(p);
            frame.open();
            find.control.focus();
        },
    };
}
