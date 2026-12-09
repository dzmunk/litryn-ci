const paths: Record<string, string> = {
    file: '<path d="M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8Z"/><path d="M14 2v6h6M12 12v6M9 15h6"/>',
    folder: '<path d="M3 7V5a2 2 0 0 1 2-2h5l2 3h7a2 2 0 0 1 2 2v2M3 7h17l-3 13H2Z"/>',
    download: '<path d="M12 3v12m-5-5 5 5 5-5M4 16v5h16v-5"/>',
    undo: '<path d="m9 5-5 5 5 5M4 10h10a6 6 0 0 1 0 12"/>',
    redo: '<path d="m15 5 5 5-5 5m5-5H10a6 6 0 0 0 0 12"/>',
    bold: '<path d="M6 3h7a5 5 0 0 1 0 10H6Zm0 10h8a4 4 0 0 1 0 8H6Z" stroke-width="2.3"/>',
    typography: '<path d="M3 6V3h18v3M12 3v14M8 17h8M3 21h18"/>',
    italic: '<path d="M10 3h10M4 21h10M15 3 9 21" stroke-width="2"/>',
    strike: '<path d="M17 5.5A4.5 3.5 0 0 0 12 4c-3 0-5 1.5-5 3.6 0 1.7 1.3 2.7 3 3.4M8 18.5A5 3.5 0 0 0 12.5 20c3 0 4.5-1.6 4.5-3.5 0-1.1-.5-2-1.5-2.7M3 12h18"/>',
    search: '<circle cx="10" cy="10" r="6.5"/><path d="m15 15 6 6"/>',
    close: '<path d="m6 6 12 12M6 18 18 6"/>',
    up: '<path d="m6 14 6-6 6 6"/>',
    down: '<path d="m6 10 6 6 6-6"/>',
    fit: '<path d="M3 5v14M21 5v14M7 8l-4 4 4 4m10-8 4 4-4 4M3 12h18"/>',
};
// Project-owned fixed SVG paths; no untrusted content reaches this markup.
export function installIcons(root: ParentNode = document) {
    for (const button of root.querySelectorAll<HTMLElement>('[data-icon]')) {
        const icon = paths[button.dataset.icon!];
        if (icon)
            button.insertAdjacentHTML(
                'afterbegin',
                `<svg class="icon" viewBox="0 0 24 24" aria-hidden="true">${icon}</svg>`,
            );
    }
}
