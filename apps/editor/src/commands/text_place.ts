// Where a text command acts: the caret or selection the person works at, on the page or in
// Source. A page selection is mapped by the worker to its exact source range; the edit made
// there is one Undo step, and the page's caret then goes to the place the edit leaves it.
// Generated text maps to no source range, so nothing is inserted in it.
import type { ChangeSpec } from '@codemirror/state';
import { say } from '../messages/say';
import type { CommandContext } from './registry';
import { settle } from './settle';
import { shellHoldsKeyboard } from '../core/shell_keyboard';

export type Made = { changes: ChangeSpec; caret?: number } | null;
export type Maker = (source: string, from: number, to: number) => Made;

export const plain =
    (make: (source: string, from: number, to: number) => ChangeSpec): Maker =>
    (source, from, to) => ({ changes: make(source, from, to) });

/** A source range (UTF-16) and whether the page held it. */
interface Place {
    from: number;
    to: number;
    page: boolean;
}

export const preview = (context: CommandContext) =>
    context.services.publication.frame.contentWindow?.litrynPreview;

/** The reveal request for the current revision: the page's `target` mapped to source, or the
 * source range `from`–`to` mapped to the page. */
export function revealBody(context: CommandContext, target: string[] | null, from = 0, to = 0) {
    const { document, revision } = context.services.session.current!;
    return {
        document,
        revision,
        kind: 'format',
        visual: !!target,
        component: false,
        target: target ?? (Array(10).fill('0') as string[]),
        from,
        to,
        wrapper: 0,
        state: 0,
    };
}

/** The place, once typed input has landed; a string says why there is none. */
export async function textPlace(context: CommandContext): Promise<Place | string> {
    const { services } = context;
    const page = services.onPage();
    const blocked = await settle(services, page ? 'page' : 'queue');
    if (blocked) return blocked;
    if (!services.onPage()) {
        if (!services.source.ready) return say('text.no-caret');
        return { ...services.source.selection(), page: false };
    }
    const p = preview(context);
    const target = p?.commandSelection(p.publication);
    if (!target) return say('text.no-caret');
    const { session } = services;
    const revision = session.current!.revision;
    const result = await session.ask(() => services.post('reveal', revealBody(context, target)));
    if (session.current?.revision !== revision) return say('editor.changed-meanwhile');
    if (result.status || !result.postSelection) return say('text.made-by-document');
    return { ...result.postSelection, page: true };
}

/** What held the keyboard in the editor's own document. */
const keyboardAt = () => (typeof document === 'undefined' ? null : document.activeElement);

/** The editing control of the shell, or Source, the person has gone to since `asked` held the keyboard. */
function movedTo(asked: Element | null): 'field' | 'source' | null {
    const now = keyboardAt();
    if (!now || now === asked) return null;
    if (shellHoldsKeyboard(now)) return 'field';
    return now.closest('.cm-editor') ? 'source' : null;
}

/** The page's caret or selection moved to the source range `from`–`to`, once the page shows it;
 * whether the page has a place for it (generated text and syntax have none). A place on a page
 * still pending (PUBLISHING "Pending pages") is shown once that page is asked for and exact. The
 * page takes
 * the keyboard, unless the person has gone to a field or Source since this was asked, when `asked`
 * held it: their keys go where they put them. */
export async function showOnPage(
    context: CommandContext,
    from: number,
    to: number,
    asked = keyboardAt(),
) {
    const { services } = context;
    if (await settle(services, 'page')) return false;
    const shown = await placeOnPage(context, from, to, asked);
    if (typeof shown === 'number') {
        // Its page is pending: that page is asked for, then the place revealed again.
        try {
            await services.session.askPage(shown);
        } catch {
            return false;
        }
        return (await placeOnPage(context, from, to, asked)) === true;
    }
    return shown;
}

/** Moves the page's selection to the range, or says the page holding it is still pending: the
 * page's number when the reveal names it (one left pending holds no place yet). */
async function placeOnPage(
    context: CommandContext,
    from: number,
    to: number,
    asked: Element | null,
) {
    const { services } = context;
    const { session } = services;
    const revision = session.current!.revision;
    const result = await session.ask(() =>
        services.post('reveal', revealBody(context, null, from, to)),
    );
    const p = preview(context);
    if (session.current?.revision !== revision) return false;
    if (result.status && typeof result.revealPage === 'number') return result.revealPage;
    if (result.status || !result.reveal || !p) return false;
    if (p.identity.publication !== result.reveal[4]) return false;
    const [story, anchor, focus] = result.reveal.slice(7) as [string, string, string];
    const moved = movedTo(asked);
    if (!p.revealSelection(p.publication, story, anchor, focus, moved !== 'source')) return false;
    if (moved !== 'source') services.usePane('document');
    if (!moved) p.focusInput(p.publication);
    return true;
}

/** Where the text that stood just before `at` now ends, found from `from` on: the caret's place
 * after an edit that wrapped or moved it. */
function after(before: string, text: string, from: number) {
    if (!before) return null;
    const found = text.indexOf(before, Math.max(0, from));
    return found < 0 ? null : found + before.length;
}

/** One source edit at `place`, as the person's own input; the keyboard stays where it was,
 * with its caret where the edit leaves it: at `caret` when the edit names one, else after the
 * text that stood before the caret (or before the selection), else where the edit maps it. */
export async function editAt(
    context: CommandContext,
    place: Place,
    changes: ChangeSpec,
    caret: number | undefined,
    userEvent: string,
) {
    const { source } = context.services;
    const old = source.text();
    source.show(place.from, place.to);
    source.edit(changes, caret, userEvent, true);
    if (!place.page) return source.focus();
    await caretBack(context, place, old, caret);
}

/** The page's caret where an edit at `place` left it, the source having read `old` before it: at
 * `caret` when the edit names one, else after the text that stood before the caret (or before the
 * selection), else at the end of Source's selection. */
export async function caretBack(
    context: CommandContext,
    place: Place,
    old: string,
    caret?: number,
) {
    const { source } = context.services;
    const near = (at: number) => old.slice(Math.max(0, at - 16), at);
    const text = source.text(),
        mapped = source.selection();
    const start = Math.max(0, place.from - 16);
    const candidates = [
        caret,
        after(near(place.to), text, start),
        after(near(place.from), text, start),
        mapped.to,
    ];
    const asked = keyboardAt();
    for (const at of new Set(candidates))
        if (at !== undefined && at !== null && (await showOnPage(context, at, at, asked))) return;
}
