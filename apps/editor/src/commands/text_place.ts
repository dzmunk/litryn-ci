// Where a text command acts: the caret or selection the person works at, on the page or in
// Source. A page selection is mapped by the worker to its exact source range; the edit made
// there is one Undo step, and the page's caret then goes to the place the edit leaves it.
// Generated text maps to no source range, so nothing is inserted in it.
import type { ChangeSpec } from '@codemirror/state';
import { caretCandidates } from '../edits/caret_after_edit';
import { say, shown } from '../messages/say';
import type { CommandContext } from './registry';
import { settle } from './settle';
import { shellHoldsKeyboard } from '../core/shell_keyboard';

/** An edit's changes, and where it leaves the caret: at `caret`, or selecting `caret`–`selectTo`
 * (a word to type over). */
export type Made = { changes: ChangeSpec; caret?: number; selectTo?: number } | null;
export type Maker = (source: string, from: number, to: number) => Made;

export const plain =
    (make: (source: string, from: number, to: number) => ChangeSpec): Maker =>
    (source, from, to) => ({ changes: make(source, from, to) });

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

/** The command that opened a dialog has finished. Give its answer a turn of its own,
 * including the return to the page's caret. A key after confirmation then waits even
 * when the new publication is current before its selection has been revealed. */
export function dialogEdit(context: CommandContext, place: Place) {
    const { session, input, source } = context.services;
    const owner = session.current?.document;
    const revision = session.current?.revision;
    const text = source.text();
    return (make: Maker) => {
        const apply = async () => {
            const current = session.current;
            if (
                !current ||
                current.document !== owner ||
                current.revision !== revision ||
                source.text() !== text
            )
                return context.notify(say('editor.changed-meanwhile'));
            const made = make(text, place.from, place.to);
            if (made)
                await editAt(
                    context,
                    place,
                    made.changes,
                    made.caret,
                    'input.vocabulary',
                    made.selectTo,
                );
        };
        const answer = input.inTurn(apply, { onPage: place.page });
        void answer.catch((error) => context.notify(shown(error)));
    };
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
    selectTo?: number,
) {
    const { source } = context.services;
    const old = source.text();
    source.show(place.from, place.to, true);
    source.edit(changes, caret, userEvent, true);
    if (place.page) return caretBack(context, place, old, caret, selectTo);
    // The page keeps the keyboard where the person has gone to it since.
    if (keyboardAt() !== context.services.publication.frame) source.focus();
}

/** The page after a change at `place` that says itself what it leaves selected, the source having
 * read `old` before it: it shows that; where it has no place for it (an object alone in its
 * paragraph) its caret goes to the text nearest to it. */
export async function selectionKept(context: CommandContext, place: Place, old: string) {
    if (await settle(context.services, 'page')) return;
    const page = preview(context);
    if (page && !page.selectionState().nativeSelection) await caretBack(context, place, old);
}

/** The page's caret where an edit at `place` left it, the source having read `old` before it: the
 * first place the page has of those `caretCandidates` gives (the edit's own `caret`, the text that
 * stood round the caret, Source's mapped selection). */
async function caretBack(
    context: CommandContext,
    place: Place,
    old: string,
    caret?: number,
    selectTo?: number,
) {
    const { source } = context.services;
    // A word to type over is selected, where the page has it.
    if (
        caret !== undefined &&
        selectTo !== undefined &&
        (await showOnPage(context, caret, selectTo))
    )
        return;
    const candidates = caretCandidates(
        old,
        source.text(),
        place.from,
        place.to,
        caret,
        source.selection().to,
    );
    const asked = keyboardAt();
    for (const at of candidates) if (await showOnPage(context, at, at, asked)) return;
}
