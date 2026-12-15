// Which controls of the shell keep the keyboard when the page's caret moves by itself
// (docs/EDITOR_APP.md, "One keyboard owner").

/** The shell's editing controls, by what they are rather than by the kit's names: a native field
 * that takes typing, and the ARIA roles that take keys (a kit dropdown is a combobox). A plain
 * button, a switch or a check box holds no keyboard: after Bold, typing goes on in the document.
 * Source's text is none of them, though a textbox: the page takes the keyboard from it, as every
 * document opens on its canvas, so the pane commands act in is the one that has the keyboard. */
const EDITING = [
    'input:not([type=button], [type=submit], [type=reset], [type=checkbox], [type=radio], [type=image], [type=hidden])',
    'select',
    'textarea',
    '[role=textbox]:not(.cm-content)',
    ...['combobox', 'listbox', 'spinbutton', 'slider', 'searchbox'].map((role) => `[role=${role}]`),
].join(', ');

/** Whether the keyboard stays where the person put it in the shell, outside the page's frame: an
 * editing control, or an open menu. */
export function shellHoldsKeyboard(active: Element | null) {
    if (!(active instanceof HTMLElement) || active instanceof HTMLIFrameElement) return false;
    const menu = active.closest('[role=menu]');
    return active.matches(EDITING) || (menu instanceof HTMLElement && !menu.hidden);
}
