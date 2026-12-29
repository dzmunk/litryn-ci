// What the Insert menu and its keys put into the text: each item's source, what it asks first, and
// where it goes (EDITING "Blocks at the caret"). The session puts it in, alike from the page and
// from Source, in one Undo step, and leaves the caret in its first text or behind it.
import { artworkNames } from '../edits/picture_names';
import { refusal, shown } from '../messages/say';
import type { InsertPlace } from '../protocol';
import { ask, dialogTurn } from './asked';
import { invalidCount } from '../edits/table_size';
import type { CommandContext } from './registry';
import { changeSelected, type Place, textPlace } from './text_place';

/** What goes in: source, its lines ended as the document ends its own, and where. */
interface Insert {
    place: InsertPlace;
    text: string;
}

/** Puts it in at the selection, which stands at `place`; throws why it cannot stand there. */
export const putIn = (context: CommandContext, place: Place, what: Insert) =>
    changeSelected(context, place, (selected) => ({
        kind: 'insert',
        ...selected,
        place: what.place,
        text: what.text,
    }));

const block = (text: string): Insert => ({ place: 'block', text });
const line = (text: string): Insert => ({ place: 'line', text });
/** A note's mark goes behind what is selected. */
const note = (text: string): Insert => ({ place: 'behind', text });
const parts = (kind: 'page' | 'column' | 'frame'): Insert => ({
    place: 'break',
    text: `\\break(${kind})`,
});

/** A figure of the artwork, its caption selected. */
const figure = (picture: string) => block(`\\figure{\n  ${picture}\n  \\caption{Caption}\n}`);

/** The first artwork the document declares. */
function artwork(source: string) {
    const [name] = artworkNames(source);
    if (!name) throw refusal('text.no-artwork');
    return name;
}

/** The chosen file goes exactly where this command was given. A selection changed while the
 * person was choosing or converting it no longer admits that change. */
function chooseImage(context: CommandContext, place: Place, figure: boolean) {
    const selection = context.services.input.selectionCommand();
    if (!selection) throw refusal('text.no-caret');
    const answer = dialogTurn(context, place);
    context.events.emit('insert-image', async (file) => {
        const why = await answer(() =>
            changeSelected(context, place, (now) => {
                if (
                    now.visual !== selection.visual ||
                    now.from !== selection.from ||
                    now.to !== selection.to ||
                    now.target.some((word, i) => word !== selection.target[i])
                )
                    throw refusal('editor.changed-meanwhile');
                return {
                    kind: 'image-edit',
                    operation: 'insert',
                    imageId: '',
                    ...file,
                    ...now,
                    place: figure ? 'block' : 'line',
                };
            }),
        );
        if (why) context.notify(why);
    });
}

/** What each item puts in at once, by its name (text_specs.ts), into a document reading `source`. */
const inserts: Record<string, (source: string) => Insert> = {
    code: () => ({ place: 'code', text: '' }),
    title: () => ({ place: 'first', text: '\\title{}' }),
    footnote: () => note('\\footnote{}'),
    endnote: () => note('\\endnote{}'),
    endnotes: () => block('\\endnotes'),
    contents: () => block('\\contents(depth: 3)'),
    'table-contents': () => block('\\contents(\\table)'),
    'figure-contents': () => block('\\contents(\\figure)'),
    'artwork-figure': (source) => figure(`\\${artwork(source)}(alt: "")`),
    'inline-artwork': (source) => line(`\\${artwork(source)}`),
    // A small black square, which Source makes any shape.
    'inline-shape': () => line('\\rectangle(width: 3mm, height: 3mm, fill: black)'),
    tab: () => line('\\tab'),
    'discretionary-hyphen': () => line('\\-'),
    'page-break': () => parts('page'),
    'column-break': () => parts('column'),
    'frame-break': () => parts('frame'),
};

/** A header when there is more than one row and a word to type over in each cell. */
function table(across: string, down: string) {
    if (invalidCount(across, down)) throw refusal('edits.table-size');
    const columns = Number(across);
    const rows = Number(down);
    const row = (word: string) => `  \\row{${Array(columns).fill(word).join(' | ')}}\n`;
    const headed = rows > 1;
    const first = headed ? `\\table(header-rows: 1){\n${row('Heading')}` : '\\table{\n';
    return block(`${first}${row('Text').repeat(headed ? rows - 1 : 1)}}`);
}

const FORMULA = 'Formula in TeX notation, such as \\frac{a}{b}';

/** What an item asks first, given the words selected, and what the answer puts in. */
interface Asked {
    title: string;
    label: string;
    value(words: string): string;
    make(answer: string): Insert;
}
const asking: Record<string, Asked> = {
    // It goes over the words selected, which are the formula first shown.
    math: {
        title: 'Inline Maths',
        label: FORMULA,
        value: (words) => words.replace(/\s+/g, ' ').trim(),
        make: (answer) => line(`\\(${answer}\\)`),
    },
    equation: {
        title: 'Equation',
        label: FORMULA,
        value: () => '',
        make: (answer) => block(`\\equation{${answer}}`),
    },
};

/** Puts the item `name` into the text at the caret or selection, once what it asks is answered. */
export async function insertItem(context: CommandContext, name: string) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    if (name === 'table') {
        const answered = dialogTurn(context, place);
        context.events.emit('ask-value', {
            title: 'Table',
            action: 'Insert',
            columns: '3',
            rows: '3',
            choose: (columns: string, rows: string) =>
                answered(() => putIn(context, place, table(columns, rows))),
        });
        return;
    }
    if (name === 'figure' || name === 'inline-image')
        return chooseImage(context, place, name === 'figure');
    const source = context.services.source.text();
    if (name === 'code' && place.from === place.to)
        return ask(
            context,
            place,
            { title: 'Code', label: 'Text to insert', value: '', action: 'Insert', literal: true },
            (text) => putIn(context, place, { place: 'code', text }),
        );
    const asked = asking[name];
    if (asked) {
        const { title, label, make } = asked;
        const value = asked.value(source.slice(place.from, place.to));
        return ask(context, place, { title, label, value, action: 'Insert' }, (answer) =>
            putIn(context, place, make(answer)),
        );
    }
    try {
        const made = await putIn(context, place, inserts[name]!(source));
        // A soft hyphen before a hyphen changes nothing.
        if (name === 'discretionary-hyphen' && !made.committed)
            throw refusal('edits.hyphen-before-hyphen');
    } catch (error) {
        context.notify(shown(error));
    }
}
