// Insert commands that make authored changes in the current text.
import { breakChanges } from '../edits/break_source';
import { linkableRange, linkChanges } from '../edits/link_source';
import { titleChanges } from '../edits/title_source';
import * as v from '../edits/vocabulary_source';
import { figuresAsking, pictures } from './picture_commands';
import { plain, type Maker } from './text_place';

/** What an insert asks before it is made: the Ask dialog's title, label, first value and action,
 * the check that refuses a place before asking, and the change made with the answer. */
export interface Asked {
    title: string;
    label: string;
    value: string;
    action: string;
    check?: (source: string, from: number, to: number) => void;
    make(source: string, from: number, to: number, answer: string): ReturnType<Maker>;
}

const changes =
    (
        make: (
            source: string,
            from: number,
            to: number,
            answer: string,
        ) => ReturnType<typeof v.tableChanges>,
    ) =>
    (source: string, from: number, to: number, answer: string) => ({
        changes: make(source, from, to, answer),
    });

/** The inserts that ask for a value, by name. */
export const asking: Record<string, Asked> = {
    ...figuresAsking,
    link: {
        title: 'Link',
        label: 'Address, or the id of a heading, page, frame or story',
        value: 'https://',
        action: 'Link',
        check: linkableRange,
        // The caret follows the link, as Word leaves it, so the next letter is after it.
        make(source, from, to, answer) {
            const made = linkChanges(source, from, to, answer);
            return { changes: made, caret: from + made[0]!.insert.length };
        },
    },
    table: {
        title: 'Table',
        label: 'Columns x rows',
        value: '3 x 3',
        action: 'Insert',
        // The first cell's word selected, to type over, as Tab selects each next one.
        make(source, from, to, answer) {
            const made = v.tableChanges(source, from, to, answer);
            const { from: at, insert } = made[0]!;
            const word = /\\row\{(\w+)/.exec(insert)!;
            const start = at + word.index + '\\row{'.length;
            return { changes: made, caret: start, selectTo: start + word[1]!.length };
        },
    },
    'cell-rotation': {
        title: 'Turn Cell',
        label: 'Degrees counter-clockwise: 0, 90, 180 or 270',
        value: '90',
        action: 'Turn',
        make: changes(v.cellRotationChanges),
    },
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
    tab: plain(v.tabChanges),
    'discretionary-hyphen': plain(v.discretionaryHyphenChanges),
    'page-break': (source, from, to) => breakChanges(source, from, to, 'page'),
    'column-break': (source, from, to) => breakChanges(source, from, to, 'column'),
    'frame-break': (source, from, to) => breakChanges(source, from, to, 'frame'),
};
