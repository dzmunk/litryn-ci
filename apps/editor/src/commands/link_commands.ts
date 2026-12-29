// The text menu's and the links' commands (commands/text_menu_commands.ts and text_specs.ts name
// them), loaded with the first one asked: Link…, Edit, Remove and Open Link. The session reads the
// link round the text and writes every change of one (EDITING "Links").
import { refusal, say } from '../messages/say';
import { ask } from './asked';
import type { CommandContext } from './registry';
import { settle } from './settle';
import { changeSelected, type Place, type Selected, selectedEdit, textPlace } from './text_place';

/** The place the person works at and the target of the link round it, null in none, as their
 * reading tells it once typed input has landed; or why nothing can be read there. */
async function linkHere(context: CommandContext) {
    const place = await textPlace(context);
    if (typeof place === 'string') return place;
    const { queries } = context.services;
    await queries.paragraph();
    const reading = queries.paragraphHeld();
    if (!reading) return say('editor.changed-meanwhile');
    const { link, refused } = reading;
    return { place, link, none: refused || say('edits.link-none') };
}

/** The links of the text selected given `link` as their target, or null: taken away, their text
 * kept. */
const linked = (link: string | null) => (selected: Selected) =>
    ({ kind: 'link-edit', ...selected, link }) as const;

/** What was typed as a link names it: a web or mail address is known without its scheme. */
function targetOf(typed: string) {
    if (/^www\.[^\s:]+$/i.test(typed)) return `https://${typed}`;
    return /^[^\s@:/]+@[^\s@:/]+\.[^\s@:/]+$/.test(typed) ? `mailto:${typed}` : typed;
}

/** The one dialog of Link… and Edit Link: a new link's target asked, or that of the link there
 * shown to be changed. */
function askTarget(context: CommandContext, place: Place, link: string | null) {
    const asked =
        link === null
            ? { title: 'Link', value: 'https://', action: 'Link' }
            : { title: 'Edit Link', value: link, action: 'Change' };
    const label = 'Address, or the id of a heading, page, frame or story';
    ask(context, place, { ...asked, label }, async (answer) => {
        // A scheme alone is no address yet.
        if (/^\w+:\/*$/.test(answer)) throw refusal('edits.link-target');
        await changeSelected(context, place, linked(targetOf(answer)));
    });
}

/** The words selected made a link, or one that says its address put at the caret; in a link, that
 * one's target is changed, as in a word processor. */
export async function insertLink(context: CommandContext) {
    const here = await linkHere(context);
    if (typeof here === 'string') return context.notify(here);
    askTarget(context, here.place, here.link);
}

export async function editLink(context: CommandContext) {
    const here = await linkHere(context);
    if (typeof here === 'string') return context.notify(here);
    if (here.link === null) return context.notify(here.none);
    askTarget(context, here.place, here.link);
}

/** The links of the text selected, or the one round the caret, made plain text. */
export async function removeLink(context: CommandContext) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    await selectedEdit(context, place, linked(null));
}

/** An address opens in a new tab; an id names a place in this document, which Edit Link shows. */
export async function openLink(context: CommandContext) {
    const here = await linkHere(context);
    if (typeof here === 'string') return context.notify(here);
    const { link: target, none } = here;
    if (target === null) return context.notify(none);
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
