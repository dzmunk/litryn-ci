// What stands round the text the person works at, for every menu and toolbar alike: read from the
// paragraph's reading, never from the source again (EDITOR_APP "Text menu").
import { say } from '../messages/say';
import type { EditorState, ParagraphReading } from '../state/slices';
import type { Availability } from './registry';

/** Whether the caret or the words selected stand in what `round` finds, or `why` not. A place in
 * Source that shows no text has no reading: the command looks there itself. */
const standsIn =
    (round: (reading: ParagraphReading) => unknown, why: string) =>
    ({ selection, model }: EditorState): Availability => {
        const reading = selection.subject.kind === 'text' ? model.paragraph : null;
        const found = reading?.state ? round(reading) : reading?.target[0] === 'source';
        return !!found || why;
    };

/** Whether text is selected, no caret: a target ends in its two places. */
const selected = ({ target }: ParagraphReading) => target.at(-1) !== target.at(-2);

export const inLink = standsIn((reading) => reading.link, say('edits.link-none'));
export const inTable = standsIn((reading) => reading.table, say('text.table-needs-caret'));
/** Whether first rows of that table repeat on every page. */
export const headed = ({ selection, model }: EditorState) =>
    selection.subject.kind === 'text' && !!model.paragraph?.table?.header;
export const overCells = standsIn(
    (reading) => reading.table && selected(reading),
    say('text.merge-needs-cells'),
);
