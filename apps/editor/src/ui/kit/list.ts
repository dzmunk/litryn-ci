// A single-selection list (listbox): arrows, Home and End move the selection; Enter or a double
// click opens the row. Rows keep their key in data-test-key.
import './list.css';
import { type Hooked, flag, hooked, make, uid } from './dom';
import { prependIcon } from './icons';

export type ListRowOptions = Hooked & {
    key: string;
    label: string;
    detail?: string;
    icon?: string;
};
type KitList = HTMLElement & {
    setRows(rows: ListRowOptions[]): void;
    selected: string | null;
    setEmpty(text: string): void;
    setLoading(loading: boolean): void;
    setError(text: string | null): void;
};
type ListOptions = Hooked & {
    label: string;
    rowTest?: string;
    onSelect?: (key: string) => void;
    onOpen?: (key: string) => void;
};
type ListState = {
    box: KitList;
    note: HTMLElement;
    rows: HTMLElement[];
    empty: string;
    current: string | null;
    options: ListOptions;
};

function select(s: ListState, key: string | null, person: boolean) {
    s.current = key;
    for (const r of s.rows) {
        const on = r.dataset.testKey === key;
        r.setAttribute('aria-selected', String(on));
        if (on) {
            s.box.setAttribute('aria-activedescendant', r.id);
            r.scrollIntoView({ block: 'nearest' });
        }
    }
    if (key === null) s.box.removeAttribute('aria-activedescendant');
    if (person && key !== null) s.options.onSelect?.(key);
}

function row(s: ListState, spec: ListRowOptions) {
    const r = hooked(make('div', 'kit-list__row'), spec.test ?? s.options.rowTest);
    r.id = uid('row');
    r.setAttribute('role', 'option');
    r.dataset.testKey = spec.key;
    if (spec.icon) prependIcon(r, spec.icon);
    const words = make('span', 'kit-list__words');
    words.append(make('span', 'kit-list__label', spec.label));
    if (spec.detail) words.append(make('span', 'kit-list__detail', spec.detail));
    r.append(words);
    r.addEventListener('click', () => select(s, spec.key, true));
    r.addEventListener('dblclick', () => s.options.onOpen?.(spec.key));
    return r;
}

function keys(s: ListState, event: KeyboardEvent) {
    const all = s.rows.map((r) => r.dataset.testKey!);
    if (!all.length) return;
    const at = s.current === null ? -1 : all.indexOf(s.current);
    const to = {
        ArrowDown: Math.min(at + 1, all.length - 1),
        ArrowUp: Math.max(at - 1, 0),
        Home: 0,
        End: all.length - 1,
    }[event.key];
    if (to !== undefined) {
        event.preventDefault();
        select(s, all[to], true);
    } else if (event.key === 'Enter' && s.current !== null) s.options.onOpen?.(s.current);
}

export function list(options: ListOptions): KitList {
    const box = hooked(make('div', 'kit-list'), options.test) as unknown as KitList;
    box.setAttribute('role', 'listbox');
    box.setAttribute('aria-label', options.label);
    box.tabIndex = 0;
    const note = make('p', 'kit-list__note');
    note.hidden = true;
    const s: ListState = { box, note, rows: [], empty: 'Empty', current: null, options };
    box.setRows = (specs) => {
        s.rows = specs.map((spec) => row(s, spec));
        box.replaceChildren(...s.rows, note);
        note.hidden = s.rows.length > 0;
        note.textContent = s.rows.length ? '' : s.empty;
        flag(note, 'error', false);
        select(s, s.rows.some((r) => r.dataset.testKey === s.current) ? s.current : null, false);
    };
    box.setEmpty = (text) => {
        s.empty = text;
        if (!s.rows.length) note.textContent = text;
    };
    box.setLoading = (loading) => box.toggleAttribute('aria-busy', loading);
    box.setError = (text) => {
        note.hidden = !text && s.rows.length > 0;
        note.textContent = text ?? (s.rows.length ? '' : s.empty);
        flag(note, 'error', !!text);
    };
    Object.defineProperty(box, 'selected', {
        get: () => s.current,
        set: (key: string | null) => select(s, key, false),
    });
    box.addEventListener('keydown', (event) => keys(s, event));
    box.setRows([]);
    return box;
}
