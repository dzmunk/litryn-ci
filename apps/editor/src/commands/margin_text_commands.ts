// Headers and footers (LANGUAGE "Headers and footers") as Properties writes them, and Insert ›
// Page Number, Header and Footer, which write the one the current page shows. Loaded when one is
// first wanted.
import { flowName } from '../edits/pages';
import { refusal, say } from '../messages/say';
import type { MarginSlot } from '../protocol';
import { headerFooterFacts, type MarginField, marginOwner } from '../edits/header_footer_facts';
import { change, refused } from './property_commands';
import type { CommandContext } from './registry';
import { preview } from './text_place';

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

/** Text typed on a page whose header or footer shows none or nothing (EDITING "Headers and
 * footers on the page"): written into the value that page shows, one Undo step, and the caret
 * after it in that page's copy. */
export function typeMarginText(context: CommandContext, arg: unknown) {
    const { publication, page, field, text } = arg as {
        publication: string;
        page: number;
        field: MarginField;
        text: string;
    };
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (!live) throw refusal('editor.no-document');
            // The page index names a copy only in the publication that held the caret.
            if (
                !publication ||
                preview(context)?.publication !== publication ||
                !context.services.publication.upToDate()
            )
                throw refusal('editor.changed-meanwhile');
            await session.changePublishing(
                { kind: 'margin-typed', index: page, field, text },
                live.document,
                live.revision,
            );
        },
        () => say('pages.margin-typed'),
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
    const name =
        owner.kind === 'document'
            ? 'the document'
            : owner.kind === 'paginate'
              ? `the text flow ${flowName(owner.id)}`
              : owner.id === owner.name
                ? `the page ${owner.name}`
                : owner.name;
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
        return refused(say('pages.page-number-shown', { owner: owner.name }));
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

/** Insert › Header or Footer: the caret in the current page's header or footer, as a double click
 * there puts it (EDITING "Headers and footers on the page"): at the start of its text, or held in
 * its margin where it shows none, for the first key typed to write it. */
export function insertMarginText(context: CommandContext, field: MarginField) {
    const state = context.state(),
        graph = state.model.publishing?.graph;
    if (!graph || graph.outcome !== 0) return refused(say('pages.margin-text-none'));
    const page = Math.max(
        0,
        graph.pages.findIndex((p) => p.id === state.selection.page),
    );
    const p = preview(context);
    if (!p?.marginAt?.(p.publication, page, field)) return refused(say('pages.margin-typed'));
    // The preview now owns the caret, and the page the keyboard. Document Settings would clear
    // that selection.
    context.services.usePane('document');
    return { kind: 'ok' } as const;
}
