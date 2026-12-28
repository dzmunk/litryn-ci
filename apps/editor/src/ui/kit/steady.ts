// Writes that keep a control steady while the page refreshes on every key: an unchanged write
// still records a mutation and may restyle, so each is made only when the value differs, and a
// list keeps the rows it still shows.

/** Sets a select's options, replacing them only when they differ: typing never rebuilds an
 * unchanged list. Preserve its choice when offered, unless the session asks for another. */
export function keepOptions(
    select: HTMLSelectElement,
    entries: readonly (readonly [string, string])[],
    selected = select.value,
) {
    const same =
        select.options.length === entries.length &&
        entries.every(
            ([value, label], i) =>
                select.options[i]!.value === value && select.options[i]!.textContent === label,
        );
    if (!same)
        select.replaceChildren(
            ...entries.map(([value, label]) => {
                const option = document.createElement('option');
                option.value = value;
                option.textContent = label;
                return option;
            }),
        );
    if (select.value !== selected && entries.some(([value]) => value === selected))
        select.value = selected;
}

/** Sets controls' disabled state, writing only those that change. The last argument is the state;
 * any before it are the controls. */
export function writeDisabled(...args: [...{ disabled: boolean }[], boolean]) {
    const value = args.pop() as boolean;
    for (const control of args as { disabled: boolean }[])
        if (control.disabled !== value) control.disabled = value;
}

/** A list whose rows stay the same elements across readings, so what is typed in a row, its
 * selection, the keyboard and a press under way stay with it through a change elsewhere. Each
 * item, by its key (`key`, one to an item), is shown by the row made for it, kept while `same`
 * holds of the item it was last shown for and this one (`refresh` brings what it shows up to
 * date); a row whose item is gone, or changed past `same`, goes, closing what it held. Only rows
 * out of place move. */
export function keyedRows<T>(
    list: Element,
    rows: {
        key(item: T): string;
        make(item: T): HTMLElement;
        same?(was: T, now: T): boolean;
        refresh?(row: HTMLElement, was: T, now: T): void;
    },
) {
    let shown = new Map<string, { item: T; row: HTMLElement }>();
    return (items: readonly T[]) => {
        const next = new Map<string, { item: T; row: HTMLElement }>();
        for (const item of items) {
            const key = rows.key(item);
            const was = shown.get(key);
            let row: HTMLElement;
            if (was && (rows.same?.(was.item, item) ?? true)) {
                row = was.row;
                rows.refresh?.(row, was.item, item);
            } else row = rows.make(item);
            next.set(key, { item, row });
        }
        for (const [key, was] of shown) if (was.row !== next.get(key)?.row) was.row.remove();
        let before = list.firstElementChild;
        for (const { row } of next.values()) {
            if (row !== before) list.insertBefore(row, before);
            before = row.nextElementSibling;
        }
        shown = next;
    };
}
