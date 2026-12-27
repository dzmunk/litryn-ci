// The text commands: formats and inserts at the caret, in the page or the source pane (the
// keyboard map of the workspace design, Word and Google Docs keys first).
import { ALIGNMENTS } from '../../host/protocol_constants.mjs';
import { say } from '../messages/say';
import { loadPart } from '../state/code_parts';
import type { EditorState, FormatFact, Mark } from '../state/slices';
import { guarded } from './document_commands';
import { setParagraph } from './paragraph_commands';
import { refused } from './property_commands';
import type { Availability, CommandContext, CommandSpec } from './registry';
import { tableSpecs } from './table_commands';
import { textMenuSpecs } from './text_menu_commands';
import { inTable, overCells } from './text_state';
import {
    editHere,
    heading,
    headingStep,
    listLevel,
    insertStructure,
    markCode,
    mergeCells,
    toggleFormat,
} from './text_commands';

const text = 'text' as const;

const fact = (state: EditorState, name: Mark): FormatFact | null => {
    const formats = state.selection.formats;
    return formats.state === 'ready' ? formats[name] : null;
};
const toggle = (name: Mark) => (context: CommandContext) =>
    context.services.input.choosing(() => toggleFormat(context, name));
const inForce = (name: Mark) => (state: EditorState) => fact(state, name)?.pressed ?? undefined;
/** A format command acts on a text selection of a current document (SELECTION_COMMAND_STATE). */
const formatAvailable =
    (name: Mark) =>
    (state: EditorState): Availability => {
        // The states of a selection just made are still being read: the command waits for them itself,
        // so a press meanwhile is never lost.
        if (state.selection.formats.state === 'busy') return true;
        const found = fact(state, name);
        if (!found) return say('text.format-needs-selection');
        return found.disabled ? found.reason : true;
    };
const format = (id: string, label: string, keys: string[], name: Mark): CommandSpec => ({
    id,
    run: guarded(toggle(name)),
    label,
    scope: text,
    turn: 'waits',
    shows: false,
    keys,
    available: formatAvailable(name),
    checked: inForce(name),
});
/** What an insert named `name` does: a heading or a script, code, or a structure. */
function insertion(name: string): (context: CommandContext) => unknown {
    if (name === 'code') return markCode;
    if (name === 'reference' || name === 'page-reference')
        return (context) =>
            loadPart(() => import('./reference_commands')).then((m) =>
                m.pickReference(context, name === 'page-reference'),
            );
    if (name === 'date')
        return (context) =>
            loadPart(() => import('./date_commands')).then((m) => m.pickDate(context));
    if (name === 'superscript' || name === 'subscript') return toggle(name);
    if (name === 'heading-promote' || name === 'heading-demote')
        return (context) => headingStep(context, name === 'heading-promote' ? -1 : 1);
    if (name === 'level-decrease' || name === 'level-increase')
        return (context) => listLevel(context, name === 'level-increase');
    if (name.startsWith('heading-')) return (context) => heading(context, Number(name.slice(-1)));
    if (name === 'merge-cells') return mergeCells;
    // Its edit loads with the first use, as the structures' do.
    if (name === 'body-text')
        return async (context) => {
            const { bodyTextChanges } = await loadPart(() => import('../edits/body_text'));
            return editHere(context, bodyTextChanges, 'input.vocabulary');
        };
    return (context) => insertStructure(context, name);
}
/** What an insert makes, as its disabled reason names it. */
const MADE: Record<string, string> = {
    superscript: 'make a superscript',
    subscript: 'make a subscript',
    code: 'mark code',
    'heading-promote': 'promote a heading',
    'body-text': 'make body text',
    'level-decrease': 'change a list item’s level',
    'level-increase': 'change a list item’s level',
    'heading-demote': 'demote a heading',
    link: 'insert a link',
    reference: 'insert a reference',
    'page-reference': 'insert a page reference',
    contents: 'insert contents',
    'figure-contents': 'insert a list of figures',
    'table-contents': 'insert a list of tables',
    'inline-image': 'insert an image',
    'inline-artwork': 'insert an artwork',
    'inline-shape': 'insert a shape',
    'artwork-figure': 'insert a figure',
    'discretionary-hyphen': 'insert a hyphen',
    'page-break': 'insert a page break',
    'column-break': 'insert a column break',
    'frame-break': 'insert a frame break',
    'numbered-list': 'insert a list',
    math: 'insert maths',
    endnotes: 'insert the endnotes',
};
/** An insert acts at a caret in text, on the page or in Source. */
const caretIn =
    (name: string) =>
    (state: EditorState): Availability => {
        if (!state.session.document) return say('text.insert-needs-document');
        if (state.selection.subject.kind === 'text') return true;
        const made =
            MADE[name] ??
            (name.startsWith('heading-') ? 'insert a heading' : `insert ${article(name)}`);
        return say('text.insert-needs-caret', { made });
    };
const article = (noun: string) => (/^[aeiou]/.test(noun) ? 'an ' : 'a ') + noun;
// A command at the caret waits for typed input to land and acts at the revision it lands on.
const atCaret =
    (shows: boolean) =>
    (
        id: string,
        name: string,
        label: string,
        options: Pick<CommandSpec, 'menuTest' | 'keys' | 'available'> = {},
    ): CommandSpec => ({
        id,
        label,
        scope: text,
        turn: 'waits',
        shows,
        run: guarded(insertion(name)),
        available: caretIn(name),
        ...options,
    });
/** Puts something in, or joins cells and what they hold. */
const insert = atCaret(true);
/** Makes the paragraph, text or cell already there into something else. */
const turnInto = atCaret(false);

/** Keyboard and Type use the same paragraph target and checks as Properties. */
function paragraphPreset(
    label: string,
    key: string,
    field: 'align' | 'leading',
    value: string,
    spec: { menuTest: string } | { id: string },
): CommandSpec {
    return {
        id: 'menuTest' in spec ? spec.menuTest : spec.id,
        ...spec,
        label,
        keys: [key],
        scope: 'text',
        shows: false,
        turn: 'waits',
        available: (state) =>
            state.selection.subject.kind === 'text' ||
            say('text.insert-needs-caret', {
                made: field === 'leading' ? 'set line spacing' : 'align paragraphs',
            }),
        async run(context) {
            const document = context.services.session.current?.document;
            if (!document) return refused(say('editor.no-document'));
            const outcome = await setParagraph(context, { document, field, value });
            if (outcome.kind === 'refused') context.notify(outcome.reason);
            return outcome;
        },
    };
}

function align(label: string, key: string, name: 'start' | 'center' | 'end' | 'justify') {
    return paragraphPreset(label, key, 'align', String(ALIGNMENTS.indexOf(name)), {
        id: 'type.align-' + name,
    });
}

export const textSpecs: readonly CommandSpec[] = [
    align('Align to Start', 'Ctrl+L', 'start'),
    align('Centre', 'Ctrl+E', 'center'),
    align('Align to End', 'Ctrl+R', 'end'),
    align('Justify', 'Ctrl+J', 'justify'),
    // One line is the default 1.2em, relative to the size of a line's text.
    paragraphPreset('Single Spacing', 'Ctrl+1', 'leading', '1.2em', { menuTest: 'type.single' }),
    paragraphPreset('1.5 Line Spacing', 'Ctrl+5', 'leading', '1.8em', {
        menuTest: 'type.one-half',
    }),
    paragraphPreset('Double Spacing', 'Ctrl+2', 'leading', '2.4em', { menuTest: 'type.double' }),
    { ...format('format.strong', 'Strong', ['Ctrl+B'], 'strong'), menuTest: 'menu.strong' },
    { ...format('format.emphasis', 'Emphasis', ['Ctrl+I'], 'emphasis'), menuTest: 'menu.emphasis' },
    {
        ...format('format.underline', 'Underline', ['Ctrl+U'], 'underline'),
        menuTest: 'menu.underline',
    },
    {
        ...format('format.strike', 'Strike', ['Alt+Shift+5', 'Ctrl+Shift+X'], 'strike'),
        menuTest: 'menu.strike',
    },
    {
        ...turnInto('format.superscript', 'superscript', 'Superscript', {
            menuTest: 'menu.superscript',
            keys: ['Ctrl+Shift+='],
        }),
        checked: inForce('superscript'),
    },
    {
        ...turnInto('format.subscript', 'subscript', 'Subscript', {
            menuTest: 'menu.subscript',
            keys: ['Ctrl+='],
        }),
        checked: inForce('subscript'),
    },
    turnInto('table.cell-rotation', 'cell-rotation', 'Turn Table Cell…', {
        menuTest: 'menu.cell-rotation',
        available: inTable,
    }),
    insert('table.merge-cells', 'merge-cells', 'Merge Table Cells', {
        menuTest: 'menu.merge-cells',
        available: overCells,
    }),
    turnInto('insert.heading-1', 'heading-1', 'Heading 1', {
        menuTest: 'insert.heading-1',
        keys: ['Ctrl+Alt+1'],
    }),
    turnInto('insert.heading-2', 'heading-2', 'Heading 2', {
        menuTest: 'insert.heading-2',
        keys: ['Ctrl+Alt+2'],
    }),
    turnInto('insert.heading-3', 'heading-3', 'Heading 3', {
        menuTest: 'insert.heading-3',
        keys: ['Ctrl+Alt+3'],
    }),
    // Word's Normal: a heading or quote made ordinary paragraphs again.
    turnInto('paragraph.body-text', 'body-text', 'Body Text', {
        menuTest: 'menu.body-text',
        keys: ['Ctrl+Shift+N'],
    }),
    turnInto('heading.promote', 'heading-promote', 'Promote Heading', {
        menuTest: 'menu.heading-promote',
    }),
    turnInto('heading.demote', 'heading-demote', 'Demote Heading', {
        menuTest: 'menu.heading-demote',
    }),
    turnInto('list.decrease-level', 'level-decrease', 'Decrease List Level', {
        menuTest: 'menu.list-decrease-level',
        keys: ['Alt+Shift+Left'],
    }),
    turnInto('list.increase-level', 'level-increase', 'Increase List Level', {
        menuTest: 'menu.list-increase-level',
        keys: ['Alt+Shift+Right'],
    }),
    turnInto('insert.list', 'list', 'List', { menuTest: 'insert.list' }),
    turnInto('insert.numbered-list', 'numbered-list', 'Numbered List', {
        menuTest: 'insert.numbered-list',
    }),
    turnInto('insert.quote', 'quote', 'Quote', { menuTest: 'insert.quote' }),
    turnInto('insert.code', 'code', 'Code', { menuTest: 'insert.code' }),
    insert('insert.link', 'link', 'Link…', { keys: ['Ctrl+K'] }),
    insert('insert.reference', 'reference', 'Reference…', { menuTest: 'menu.reference' }),
    insert('insert.page-reference', 'page-reference', 'Page Reference…', {
        menuTest: 'menu.page-reference',
    }),
    insert('insert.footnote', 'footnote', 'Footnote', {
        menuTest: 'menu.footnote',
        keys: ['Ctrl+Alt+F'],
    }),
    insert('insert.endnote', 'endnote', 'Endnote', {
        menuTest: 'menu.endnote',
        keys: ['Ctrl+Alt+D'],
    }),
    insert('insert.endnotes', 'endnotes', 'Endnotes', { menuTest: 'menu.endnotes' }),
    insert('insert.figure', 'figure', 'Figure', { menuTest: 'insert.figure' }),
    insert('insert.artwork-figure', 'artwork-figure', 'Artwork Figure…', {
        menuTest: 'menu.artwork-figure',
    }),
    insert('insert.inline-image', 'inline-image', 'Image in Text', {
        menuTest: 'menu.inline-image',
    }),
    insert('insert.inline-artwork', 'inline-artwork', 'Artwork in Text', {
        menuTest: 'menu.inline-artwork',
    }),
    insert('insert.inline-shape', 'inline-shape', 'Shape in Text', {
        menuTest: 'menu.inline-shape',
    }),
    insert('insert.table', 'table', 'Table…', { menuTest: 'menu.table' }),
    insert('insert.math', 'math', 'Inline Maths', { menuTest: 'menu.math' }),
    insert('insert.equation', 'equation', 'Equation', { menuTest: 'menu.equation' }),
    insert('insert.tab', 'tab', 'Tab', { menuTest: 'menu.tab' }),
    insert('insert.discretionary-hyphen', 'discretionary-hyphen', 'Discretionary Hyphen', {
        menuTest: 'menu.discretionary-hyphen',
    }),
    insert('insert.page-break', 'page-break', 'Page Break', {
        menuTest: 'menu.page-break',
        keys: ['Ctrl+Enter'],
    }),
    insert('insert.column-break', 'column-break', 'Column Break', {
        menuTest: 'menu.column-break',
        keys: ['Ctrl+Shift+Enter'],
    }),
    insert('insert.frame-break', 'frame-break', 'Frame Break', {
        menuTest: 'menu.frame-break',
    }),
    insert('insert.contents', 'contents', 'Contents', { menuTest: 'menu.contents' }),
    insert('insert.title', 'title', 'Title', { menuTest: 'menu.title' }),
    insert('insert.date', 'date', 'Date…', { menuTest: 'menu.date' }),
    insert('insert.figure-contents', 'figure-contents', 'List of Figures', {
        menuTest: 'menu.figure-contents',
    }),
    insert('insert.table-contents', 'table-contents', 'List of Tables', {
        menuTest: 'menu.table-contents',
    }),
    ...textMenuSpecs,
    ...tableSpecs,
];
