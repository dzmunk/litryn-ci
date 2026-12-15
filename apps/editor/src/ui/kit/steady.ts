// Writes that keep a control steady while the page refreshes on every key: an unchanged write
// still records a mutation and may restyle, so each is made only when the value differs.

/** Sets a select's options, replacing them only when they differ: typing never rebuilds an
 * unchanged list. */
export function keepOptions(
    select: HTMLSelectElement,
    entries: readonly (readonly [string, string])[],
) {
    const same =
        select.options.length === entries.length &&
        entries.every(
            ([value, label], i) =>
                select.options[i]!.value === value && select.options[i]!.textContent === label,
        );
    if (same) return;
    select.replaceChildren(
        ...entries.map(([value, label]) => {
            const option = document.createElement('option');
            option.value = value;
            option.textContent = label;
            return option;
        }),
    );
}

/** Sets controls' disabled state, writing only those that change. The last argument is the state;
 * any before it are the controls. */
export function writeDisabled(...args: [...{ disabled: boolean }[], boolean]) {
    const value = args.pop() as boolean;
    for (const control of args as { disabled: boolean }[])
        if (control.disabled !== value) control.disabled = value;
}
