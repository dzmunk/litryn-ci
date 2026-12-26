// What a format button or the Text toolbar chooses at the page's caret is for the text typed next
// there (EDITOR_APP "Formats at a caret"): a mark, a text property's value, a character style. It is
// read there with what is chosen already, so the toolbar shows what that text will have; nothing is
// written.
import type { TypedFormat } from '../protocol';
import type { CommandContext } from './registry';
import { settle } from './settle';

type Chosen = readonly TypedFormat[];

/** Chooses at the page's caret what `make` makes of what is chosen there: '' once it is, else why it
 * cannot be written there. The text keeps the keyboard, or takes it back unless the person has gone
 * to a field since `held` had it. A caret that goes elsewhere meanwhile takes none. */
export async function typeNext(
    { services }: CommandContext,
    make: (chosen: Chosen) => Chosen,
    held: Element | null = null,
): Promise<string> {
    const { input, queries } = services;
    const at = input.caret()?.at;
    for (;;) {
        const caret = input.caret();
        if (!caret || caret.at !== at) return '';
        const why = await queries.choose(make(caret.chosen));
        if (why === '') input.goOn(held);
        if (why !== null) return why;
        // Its page was replaced as it was read: the caret is read on the new one.
        const blocked = await settle(services, 'page');
        if (blocked) return blocked;
    }
}
