// What stands round the text the person works at, for every menu and toolbar alike: read from the
// paragraph's reading, never from the source again (EDITOR_APP "Text menu").
import { say } from '../messages/say';
import type { EditorState, ParagraphReading } from '../state/slices';
import type { ParagraphKind } from '../protocol';
import type { Availability } from './registry';
import { kindRefusal } from './text_commands';

/** The reading of the text the person works at; null while something else is chosen. */
const textRead = ({ selection, model }: EditorState) =>
    selection.subject.kind === 'text' ? model.paragraph : null;

/** A list or a quotation is on where all the paragraphs touched are in one. */
export const inKind = (kind: ParagraphKind) => (state: EditorState) =>
    textRead(state)?.kinds.now.includes(kind) ?? false;

/** Only the session knows which paragraph kinds can be applied. During a new reading or
 * in Source outside the text a page shows, the command itself checks the paragraphs. */
export function canMake(state: EditorState, kind: ParagraphKind): Availability {
    const read = textRead(state);
    if (!read?.state || read.kinds.can.includes(kind)) return true;
    if (kind === 'body') {
        if (read.kinds.named) return say('refusals.heading-named');
        if (read.kinds.now.includes(kind)) return say('text.already-body');
    }
    return kindRefusal(kind);
}

/** Whether the caret or the words selected stand in what `round` finds, or `why` not. A place in
 * Source that shows no text has no reading: the command looks there itself. */
const standsIn =
    (round: (reading: ParagraphReading) => unknown, why: string) =>
    (state: EditorState): Availability => {
        const reading = textRead(state);
        const found = reading?.state ? round(reading) : reading?.target[0] === 'source';
        return !!found || why;
    };

/** Whether text is selected, no caret: a target ends in its two places. */
const selected = ({ target }: ParagraphReading) => target.at(-1) !== target.at(-2);

export const inLink = standsIn((reading) => reading.link !== null, say('edits.link-none'));
export const inTable = standsIn((reading) => reading.table, say('text.table-needs-caret'));
/** What a table's commands read of the table the text stands in; undefined in none. */
const table = (state: EditorState) => textRead(state)?.table;
/** Whether first rows of that table repeat on every page. */
export const headed = (state: EditorState) => !!table(state)?.header;
/** Whether that table stands whole in a column that holds it. */
export const whole = (state: EditorState) => !!table(state)?.whole;
/** Whether the cells the text stands in are all turned by so many degrees. */
export const turned = (degrees: number) => (state: EditorState) => table(state)?.turn === degrees;
export const overCells = standsIn(
    (reading) => reading.table && selected(reading),
    say('text.merge-needs-cells'),
);
