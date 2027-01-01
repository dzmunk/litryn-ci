// The commands a right click on text offers beside the formats and Link (EDITOR_APP "Text menu"):
// Cut, Copy and Paste through the page's own clipboard route, Select All, and Edit, Remove and Open Link for
// the link the caret stands in.
import { say } from '../messages/say';
import { loadPart } from '../state/code_parts';
import type { CommandContext, CommandSpec } from './registry';
import { preview } from './text_place';
import { inLink } from './text_state';

// The text menu and the link commands load with the first one asked (commands/link_commands.ts).
const links = () => loadPart(() => import('./link_commands'));

const clipboardHint = {
    cut: 'text.cut-by-keys',
    copy: 'text.copy-by-keys',
    paste: 'text.paste-by-keys',
} as const;

/** Whether the browser keeps its clipboard from menus, so that Paste says its keys: asked once, as
 * it holds for the page's life, and asking reads the editor's layout. */
let pasteKeys: boolean | undefined;
const pasteByKeys = () =>
    (pasteKeys ??= typeof document !== 'undefined' && !document.queryCommandEnabled?.('paste'));

/** The page's own clipboard route, asked from a menu: the page's text input takes the keyboard
 * and the browser runs its Cut, Copy or Paste there, as the keys would, so the clipboard event the
 * page hears is the browser's own. A browser that keeps its clipboard from menus refuses, and the
 * person is told which keys do it. */
function clipboard(context: CommandContext, verb: keyof typeof clipboardHint) {
    const frame = context.services.publication.frame;
    const p = preview(context);
    const page = frame.contentDocument;
    if (!p || !page) return context.notify(say('text.no-caret'));
    frame.focus({ preventScroll: true });
    p.focusInput(p.publication);
    let done = false;
    try {
        done = page.execCommand(verb);
    } catch {
        done = false;
    }
    if (!done) context.notify(say(clipboardHint[verb]));
}

/** The whole story the caret stands in selected, as Ctrl+A on the page selects it: through the
 * page's own caret route (`moveCaret`). */
function selectAll(context: CommandContext) {
    const p = preview(context);
    const frame = context.services.publication.frame;
    if (!p) return context.notify(say('text.no-caret'));
    frame.focus({ preventScroll: true });
    p.focusInput(p.publication);
    if (!p.moveCaret?.(p.publication, { key: 'a', shift: false, unit: true }))
        context.notify(say('text.no-caret'));
}

export const textMenuSpecs: readonly CommandSpec[] = [
    {
        id: 'text.context-menu',
        label: 'Text Menu',
        scope: 'text',
        shows: false,
        // Its turn on the page is asked for in the right click's own task, behind the press that
        // right click made, so a key pressed after it (Escape) comes after both; its code loads
        // in that turn.
        run: async (context, arg) => {
            await context.services.input.inTurn(
                async () => (await links()).openTextMenu(context, arg),
                { onPage: true },
            );
        },
    },
    {
        id: 'edit.cut',
        label: 'Cut',
        shortcut: 'Ctrl+X',
        menuTest: 'menu.cut',
        scope: 'text',
        shows: true,
        run: (context) => clipboard(context, 'cut'),
    },
    {
        id: 'edit.copy',
        label: 'Copy',
        shortcut: 'Ctrl+C',
        menuTest: 'menu.copy',
        scope: 'text',
        shows: false,
        run: (context) => clipboard(context, 'copy'),
    },
    {
        id: 'edit.paste',
        label: 'Paste',
        shortcut: 'Ctrl+V',
        menuTest: 'menu.paste',
        scope: 'text',
        shows: true,
        // Where the browser keeps its clipboard from menus, the item says which keys paste.
        title: () => (pasteByKeys() ? 'Paste (press Ctrl+V)' : 'Paste'),
        run: (context) => clipboard(context, 'paste'),
    },
    {
        id: 'edit.select-all',
        label: 'Select All',
        shortcut: 'Ctrl+A',
        menuTest: 'menu.select-all',
        scope: 'text',
        shows: false,
        run: selectAll,
    },
    {
        id: 'link.edit',
        label: 'Edit Link…',
        menuTest: 'menu.edit-link',
        scope: 'text',
        available: inLink,
        shows: false,
        run: async (context) => (await links()).editLink(context),
    },
    {
        id: 'link.remove',
        label: 'Remove Link',
        menuTest: 'menu.remove-link',
        scope: 'text',
        available: inLink,
        shows: true,
        turn: 'waits',
        run: async (context) => (await links()).removeLink(context),
    },
    {
        id: 'link.open',
        label: 'Open Link',
        menuTest: 'menu.open-link',
        scope: 'text',
        available: inLink,
        shows: false,
        run: async (context) => (await links()).openLink(context),
    },
];
