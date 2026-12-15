// Headers and footers (LANGUAGE "Headers and footers") as Properties writes them, and Insert ›
// Page Number, Header and Footer, which write the document's. Loaded when one is first wanted.
import { refusal, say } from '../messages/say';
import type { MarginSlot } from '../protocol';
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

/** The document's footer as written, by slot, or null where it writes another value. */
function documentFooter(context: CommandContext): MarginSlot[] | null {
    const graph = context.state().model.publishing?.graph;
    const written = graph?.margins.find((m) => m.owner === 'document' && m.field === 'footer');
    if (!written) return [null, null, null, null, null];
    if (written.slots.some((slot) => slot.kind === 'other')) return null;
    return written.slots.map((slot) =>
        slot.kind === 'unset' ? null : slot.kind === 'none' ? 'none' : { text: slot.text },
    );
}

/** Insert › Page Number: the document's footer, `{\page-number}`, or the number at the end of
 * each text of the footer already there (LANGUAGE "Headers and footers"). */
export function insertPageNumber(context: CommandContext) {
    const now = documentFooter(context);
    if (!now) return refused(say('pages.margin-text'));
    const slots: MarginSlot[] = now.every((slot) => slot === null)
        ? [{ text: '\\page-number' }, null, null, null, null]
        : now.map((slot) =>
              slot && slot !== 'none'
                  ? { text: slot.text ? `${slot.text} \\page-number` : '\\page-number' }
                  : slot,
          );
    return setMarginText(context, { owner: '', field: 'footer', slots });
}

/** Insert › Header or Footer: the document's, empty where none is written, and its field in
 * Properties takes the keyboard. */
export async function insertMarginText(context: CommandContext, field: 'header' | 'footer') {
    const graph = context.state().model.publishing?.graph;
    const written = graph?.margins.some((m) => m.owner === 'document' && m.field === field);
    const outcome = written
        ? undefined
        : await setMarginText(context, {
              owner: '',
              field,
              slots: [{ text: '' }, null, null, null, null],
          });
    context.events.emit('show-document');
    context.events.emit('edit-margin-text', field);
    return outcome;
}
