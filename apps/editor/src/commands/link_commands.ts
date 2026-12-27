// The text menu's and the links' commands (commands/text_menu_commands.ts names them), loaded with
// the first one asked: Edit, Remove and Open Link for the link the caret stands in.
import { linkedTo, relinkChanges, unlinkChanges } from '../edits/link_source';
import { say } from '../messages/say';
import type { CommandContext } from './registry';
import { settle } from './settle';
import { dialogEdit, editAt, textPlace } from './text_place';

/** The link the caret or the words selected stand in, as their reading tells it once typed input has
 * landed, and the place; or why there is none. */
async function linkHere(context: CommandContext) {
    const place = await textPlace(context);
    if (typeof place === 'string') return place;
    const { queries } = context.services;
    await queries.paragraph();
    const reading = queries.paragraphHeld();
    if (!reading) return say('editor.changed-meanwhile');
    return reading.link ? { place, link: reading.link } : reading.refused || say('edits.link-none');
}

export async function editLink(context: CommandContext) {
    const here = await linkHere(context);
    if (typeof here === 'string') return context.notify(here);
    const edit = dialogEdit(context, here.place);
    context.events.emit('ask-value', {
        title: 'Edit Link',
        label: 'Address, or the id of a heading, page, frame or story',
        value: linkedTo(here.link),
        action: 'Change',
        choose(answer) {
            edit(() => ({ changes: relinkChanges(here.link, answer) }));
        },
    });
}

/** An address opens in a new tab; an id names a place in this document, which Edit Link shows. */
export async function openLink(context: CommandContext) {
    const here = await linkHere(context);
    if (typeof here === 'string') return context.notify(here);
    const target = linkedTo(here.link);
    if (!/^(https?|mailto):/i.test(target))
        return context.notify(say('text.link-not-address', { target }));
    window.open(target, '_blank', 'noopener,noreferrer');
}

/** A right click on text: its menu opens at `x`, `y` of the window ('text-menu'), in the turn its
 * command takes on the page after the press the right click made (text_menu_commands.ts), once the
 * place that press chose is read: what stands there is what the menu offers. */
export async function openTextMenu(context: CommandContext, arg: unknown) {
    if (!(await settle(context.services, 'page'))) await context.services.queries.paragraph();
    context.events.emit('text-menu', arg as { x: number; y: number; back: () => void });
}

/** The link the caret stands in made plain text, its text kept: one edit, one Undo step. */
export async function removeLink(context: CommandContext) {
    const here = await linkHere(context);
    if (typeof here === 'string') return context.notify(here);
    const changes = unlinkChanges(context.services.source.text(), here.link);
    return editAt(context, here.place, changes, undefined, 'input.vocabulary');
}
