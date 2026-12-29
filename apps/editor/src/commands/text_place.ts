// Where a text command acts: the caret or selection the person works at, on the page or in
// Source. A page selection is mapped by the worker to its exact source range; the edit made
// there is one Undo step, and the page's caret then goes to the place the edit leaves it.
// Generated text maps to no source range, so nothing is inserted in it.
import { ChangeRefused } from '../core/session_publishing';
import { refusal, say, shown } from '../messages/say';
import type { PublishingChange } from '../protocol';
import type { CommandContext } from './registry';
import { settle } from './settle';
import { shellHoldsKeyboard } from '../core/shell_keyboard';

/** A source range (UTF-16) and whether the page held it. */
export interface Place {
    from: number;
    to: number;
    page: boolean;
}

export const preview = (context: CommandContext) =>
    context.services.publication.frame.contentWindow?.litrynPreview;

/** The reveal request for the current revision: the page's `target` mapped to source, or the
 * source range `from`–`to` mapped to the page. */
function revealBody(context: CommandContext, target: string[] | null, from = 0, to = 0) {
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
    const result = await session.ask(() => services.ask('reveal', revealBody(context, target)));
    if (session.current?.revision !== revision) return say('editor.changed-meanwhile');
    if (result.status || !result.postSelection) return say('text.made-by-document');
    return { ...result.postSelection, page: true };
}

/** What held the keyboard in the editor's own document. */
export const keyboardAt = () => (typeof document === 'undefined' ? null : document.activeElement);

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
        services.ask('reveal', revealBody(context, null, from, to)),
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

/** The text selected, on the page or in Source, as a command names it. */
export type Selected = NonNullable<
    ReturnType<CommandContext['services']['input']['selectionCommand']>
>;

/** A change the session makes of the text selected, which stands at `place`, one Undo step, what it
 * leaves selected shown on the page; refused, it throws why. */
export async function changeSelected(
    context: CommandContext,
    place: Place,
    make: (selected: Selected) => PublishingChange,
) {
    const { session, input } = context.services;
    const selected = input.selectionCommand();
    const live = session.current;
    if (!selected || !live) throw refusal('text.no-caret');
    const made = await session.changePublishing(make(selected), live.document, live.revision);
    if (place.page && made.committed) await settle(context.services, 'page');
    return made;
}

/** The same change, or null where it is refused, which says why: `otherwise` where the session gives
 * no reason. */
export async function selectedEdit(
    context: CommandContext,
    place: Place,
    make: (selected: Selected) => PublishingChange,
    otherwise?: string,
) {
    try {
        return await changeSelected(context, place, make);
    } catch (error) {
        context.notify(otherwise && error instanceof ChangeRefused ? otherwise : shown(error));
        return null;
    }
}
