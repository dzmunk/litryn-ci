// Show Declaration: from the name at Source's caret to where the document declares it, as
// `litryn lsp` finds it (EDITOR_APP "Source completion"). One in another file is said with that
// file, for opening it here would leave this one's Undo.
import { say } from '../messages/say';
import type { CommandContext } from './registry';

/** A place the language service gives (LocationLink): its file, '' for this text, and the name
 * there. */
type Link = {
    targetUri: string;
    targetSelectionRange: { start: { character: number }; end: { character: number } };
};

/** Selects the name where it is declared, and from there the next place of one declared in several,
 * as each face of a family is. `pressed`: asked for by a press on it, which may be on anything, so
 * a name that nothing declares is let be. */
export async function showDeclaration({ services, notify }: CommandContext, pressed: boolean) {
    const { session, source } = services;
    let caret = 0,
        asked: string | undefined;
    const answer = await session.queryLanguage('textDocument/definition', () => {
        asked = session.current?.revision;
        return (caret = source.selection().to);
    });
    // The person typed on meanwhile.
    if (session.current?.revision !== asked || session.pending.length || source.composing) return;
    const links = (answer ?? []) as Link[];
    if (!links.length) return pressed ? undefined : notify(say('reveal.no-declaration'));
    const here = links.findIndex(
        ({ targetUri, targetSelectionRange: { start, end } }) =>
            !targetUri && start.character <= caret && caret <= end.character,
    );
    const { targetUri, targetSelectionRange } = links[(here + 1) % links.length]!;
    if (targetUri) return notify(say('reveal.declared-in', { file: targetUri }));
    source.show(targetSelectionRange.start.character, targetSelectionRange.end.character);
    source.focus();
}
