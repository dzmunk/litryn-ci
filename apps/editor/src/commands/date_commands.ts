// Insert › Date… (LANGUAGE "\today"): at the caret, on the page or in Source, the Date dialog
// offers each format as it prints today in the text's language; the one chosen is written as text,
// or, to update when the document opens, as `\today`. One edit, one Undo step.
import { DATE_FORMATS, dateChanges, dateText, today } from '../edits/dates';
import type { CommandContext } from './registry';
import { dialogEdit, textPlace } from './text_place';

/** Opens the Date dialog at the caret, its formats in the language of the text it is in. */
export async function pickDate(context: CommandContext) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const language = context.state().model.composition?.state?.language.text || 'en-us';
    const day = today();
    const rows = DATE_FORMATS.map((format) => dateText(day, language, format));
    const edit = dialogEdit(context, place);
    context.events.emit('pick-date', {
        rows,
        choose(index, update) {
            edit((source, from, to) =>
                dateChanges(
                    source,
                    from,
                    to,
                    DATE_FORMATS[index] ?? null,
                    rows[index] ?? '',
                    update,
                ),
            );
        },
    });
}
