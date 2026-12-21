// Insert commands that make authored changes in the current text.
import { breakChanges } from '../edits/break_source';
import { titleChanges } from '../edits/title_source';
import * as v from '../edits/vocabulary_source';
import { pictures } from './picture_commands';
import { plain, type Maker } from './text_place';

/** Asks the person for a value; null when they cancel. */
const asked = (question: string, value?: string) => window.prompt(question, value);

const prompted =
    (question: string, value: string | undefined, make: typeof v.tableChanges): Maker =>
    (source, from, to) => {
        const answer = asked(question, value);
        return answer === null ? null : { changes: make(source, from, to, answer) };
    };

const contents = (kind: 'headings' | 'tables' | 'figures') =>
    plain((source, from, to) => v.contentsChanges(source, from, to, kind));

/** Each structure the Insert menu adds, by its name. */
export const structures: Record<string, Maker> = {
    ...pictures,
    title: titleChanges,
    footnote: v.footnoteChanges,
    endnote: v.endnoteChanges,
    math: v.mathChanges,
    equation: v.equationChanges,
    endnotes: plain(v.endnotesChanges),
    contents: contents('headings'),
    'table-contents': contents('tables'),
    'figure-contents': contents('figures'),
    link: prompted(
        'Link address, or the id of a heading, page, frame or story',
        undefined,
        v.linkChanges,
    ),
    tab: plain(v.tabChanges),
    table: prompted('Columns x rows', '3 x 3', v.tableChanges),
    'cell-rotation': prompted(
        'Turn the cell by 0, 90, 180 or 270 degrees, counter-clockwise',
        '90',
        v.cellRotationChanges,
    ),
    'discretionary-hyphen': plain(v.discretionaryHyphenChanges),
    'page-break': (source, from, to) => breakChanges(source, from, to, 'page'),
    'column-break': (source, from, to) => breakChanges(source, from, to, 'column'),
    'frame-break': (source, from, to) => breakChanges(source, from, to, 'frame'),
};
