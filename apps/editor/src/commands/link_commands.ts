// The text menu's and the links' commands (commands/text_menu_commands.ts names them), loaded with
// the first one asked: Edit, Remove and Open Link for the link the caret stands in, and the text
// menu, which offers the link items in a link and the table items in a table.
import { linkAt, relinkChanges, unlinkChanges } from '../edits/link_source';
import { tableAt } from '../edits/table_read';
import { say } from '../messages/say';
import type { CommandContext } from './registry';
import { editHere } from './text_commands';
import { dialogEdit, plain, textPlace } from './text_place';

/** The link the caret stands in, read as the page shows it now; null when it stands in none. */
async function linkHere(context: CommandContext) {
    const place = await textPlace(context);
    if (typeof place === 'string') return null;
    const link = linkAt(context.services.source.text(), place.from, place.to);
    return link ? { place, link } : null;
}

export async function editLink(context: CommandContext) {
    const here = await linkHere(context);
    if (!here) return context.notify(say('edits.link-none'));
    const edit = dialogEdit(context, here.place);
    context.events.emit('ask-value', {
        title: 'Edit Link',
        label: 'Address, or the id of a heading, page, frame or story',
        value: here.link.target,
        action: 'Change',
        choose(answer) {
            edit(plain((source, from, to) => relinkChanges(source, from, to, answer)));
        },
    });
}

/** An address opens in a new tab; an id names a place in this document, which Edit Link shows. */
export async function openLink(context: CommandContext) {
    const here = await linkHere(context);
    if (!here) return context.notify(say('edits.link-none'));
    const target = here.link.target;
    if (!/^(https?|mailto):/i.test(target))
        return context.notify(say('text.link-not-address', { target }));
    window.open(target, '_blank', 'noopener,noreferrer');
}

/** A right click on text: its menu opens at `x`, `y` of the window, with the link items when the
 * caret stands in a link and the table items in a table ('text-menu'). It is built in the turn its
 * command takes on the page after the press the right click made (text_menu_commands.ts), from
 * the place that press chose. */
export async function openTextMenu(context: CommandContext, arg: unknown) {
    const at = arg as { x: number; y: number; back: () => void };
    const place = await textPlace(context);
    const source = context.services.source.text();
    const here = typeof place === 'string' ? null : place;
    const link = here && linkAt(source, here.from, here.to);
    const table = !!here && !!tableAt(source, here.from, here.to);
    context.events.emit('text-menu', { ...at, link: link ? link.target : null, table });
}

/** The link the caret stands in made plain text, its text kept: one edit, one Undo step. */
export function removeLink(context: CommandContext) {
    return editHere(context, plain(unlinkChanges), 'input.vocabulary');
}
