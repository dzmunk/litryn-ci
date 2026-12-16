// Headers and footers (LANGUAGE "Headers and footers") as Properties writes them, and Insert ›
// Page Number, Header and Footer, which write the one the current page shows. Loaded when one is
// first wanted.
import { refusal, say } from '../messages/say';
import type { MarginSlot } from '../protocol';
import { headerFooterFacts, type MarginField, marginOwner } from '../edits/header_footer_facts';
import { change, refused } from './property_commands';
import type { CommandContext } from './registry';

/** A header or footer as Properties writes it (LANGUAGE "Headers and footers"): its owner (empty
 * for the document) and by slot (the value, then first, left, right, rest) none or its text. */
type MarginProperty = { owner: string; field: 'header' | 'footer'; slots: MarginSlot[] };

export function setMarginText(context: CommandContext, arg: unknown) {
    const { owner, field, slots } = arg as MarginProperty;
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            await session.changePublishing(
                { kind: 'margin-text', owner, field, slots },
                live.document,
                live.revision,
            );
        },
        () => say('pages.margin-text'),
    );
}

/** The owner whose header or footer the current page shows, with its value of `field` as
 * written, by slot, or null where it writes another value; undefined before the page's owners
 * are read. */
function shownOwner(context: CommandContext, field: MarginField) {
    const facts = headerFooterFacts(context.state());
    if (!facts) return undefined;
    const owner = facts.owners[marginOwner(facts, field)]!;
    // Named as Properties lists it: the document, or its kind and name.
    const name = owner.kind === 'document' ? 'the document' : `the ${owner.kind} ${owner.name}`;
    return { id: owner.id, name, value: owner[field] };
}

/** Insert › Page Number: on the footer the current page shows (LANGUAGE "Headers and footers"),
 * `{\page-number}` where none is written, else the number at the end of each of its texts; a
 * footer whose text already holds the number says so and changes nothing. */
export function insertPageNumber(context: CommandContext) {
    const owner = shownOwner(context, 'footer');
    if (!owner) return refused(say('pages.margin-text-none'));
    const now = owner.value;
    if (!now) return refused(say('pages.margin-text'));
    if (now.some((slot) => slot && slot !== 'none' && slot.text.includes('\\page-number'))) {
        const reason = say('pages.page-number-shown', { owner: owner.name });
        context.notify(reason);
        return refused(reason);
    }
    const slots: MarginSlot[] = now.every((slot) => slot === null)
        ? [{ text: '\\page-number' }, null, null, null, null]
        : now.map((slot) =>
              slot && slot !== 'none'
                  ? { text: slot.text ? `${slot.text} \\page-number` : '\\page-number' }
                  : slot,
          );
    return setMarginText(context, { owner: owner.id, field: 'footer', slots });
}

/** Insert › Header or Footer: the one the current page shows, the document's written empty where
 * no owner writes one, and its field in Properties takes the keyboard. */
export async function insertMarginText(context: CommandContext, field: MarginField) {
    const owner = shownOwner(context, field);
    if (!owner) return refused(say('pages.margin-text-none'));
    const written = owner.value?.some((slot) => slot !== null) ?? true;
    const outcome = written
        ? undefined
        : await setMarginText(context, {
              owner: owner.id,
              field,
              slots: [{ text: '' }, null, null, null, null],
          });
    context.events.emit('show-document');
    context.events.emit('edit-margin-text', field);
    return outcome;
}
