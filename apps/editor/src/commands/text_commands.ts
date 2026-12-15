// What the text commands do: structure, code and headings inserted at the caret on the page or
// in Source as one edit each, and formats made or removed at the selection by the native
// planner.
import type { ChangeSpec } from '@codemirror/state';
import { codeChanges } from '../edits/code_source';
import { headingStepChanges } from '../edits/heading_source';
import * as p from '../edits/picture_source';
import * as v from '../edits/vocabulary_source';
import { breakChanges } from '../edits/break_source';
import type { CommandContext } from './registry';
import { formatRefusal } from '../core/visual_formats';
import { ChangeRefused } from '../core/session_publishing';
import { refusal, say, shown } from '../messages/say';
import { settle } from './settle';
import { caretBack, editAt, textPlace } from './text_place';

type Made = { changes: ChangeSpec; caret?: number } | null;
type Maker = (source: string, from: number, to: number) => Made;

const plain =
    (make: (source: string, from: number, to: number) => ChangeSpec): Maker =>
    (source, from, to) => ({ changes: make(source, from, to) });

/** Asks the person for a value; null when they cancel. */
const asked = (question: string, value?: string) => window.prompt(question, value);

function figure(source: string, from: number, to: number): Made {
    const files = p.imageFiles(source);
    if (!files.length) throw refusal('text.figure-needs-image');
    const label = asked('Label for this figure', 'figure-1');
    return label === null ? null : { changes: p.figureChanges(source, from, to, files[0], label) };
}

function artworkFigure(source: string, from: number, to: number): Made {
    const artworks = p.artworkNames(source);
    if (!artworks.length) throw refusal('text.no-artwork');
    const label = asked('Label for this figure', 'figure-1');
    return label === null
        ? null
        : { changes: p.artworkFigureChanges(source, from, to, artworks[0], label) };
}

function inlineArtwork(source: string, from: number, to: number): Made {
    const artworks = p.artworkNames(source);
    if (!artworks.length) throw refusal('text.no-artwork');
    return { changes: p.inlineArtworkChanges(source, from, to, artworks[0]) };
}

function inlineImage(source: string, from: number, to: number): Made {
    const files = p.imageFiles(source);
    if (!files.length) throw refusal('text.inline-needs-image');
    return { changes: p.inlineImageChanges(source, from, to, files[0]) };
}

const prompted =
    (question: string, value: string | undefined, make: typeof v.tableChanges): Maker =>
    (source, from, to) => {
        const answer = asked(question, value);
        return answer === null ? null : { changes: make(source, from, to, answer) };
    };

const contents = (kind: 'headings' | 'tables' | 'figures') =>
    plain((source, from, to) => v.contentsChanges(source, from, to, kind));

/** Each structure the Insert menu adds, by its name. */
const STRUCTURES: Record<string, Maker> = {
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
    'artwork-figure': artworkFigure,
    'inline-artwork': inlineArtwork,
    'inline-shape': plain(p.inlineShapeChanges),
    'inline-image': inlineImage,
    figure,
};

/** One edit at the caret the person works at, on the page or in Source, made by `make` from
 * the source text and the caret's range; it waits for typed input to land first. */
async function editHere(context: CommandContext, make: Maker, userEvent: string) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    try {
        const made = make(context.services.source.text(), place.from, place.to);
        if (made) await editAt(context, place, made.changes, made.caret, userEvent);
    } catch (error) {
        context.notify(shown(error));
    }
}

/** The table cells the selection runs across, on the page or in Source, and every cell between
 * them, merged into one (LANGUAGE §8): one checked edit, one Undo step. */
export async function mergeCells(context: CommandContext) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    if (place.from === place.to) return context.notify(say('text.merge-needs-cells'));
    const { session } = context.services;
    const live = session.current;
    if (!live) return context.notify(say('editor.no-document'));
    try {
        const change = { kind: 'table-join' as const, from: place.from, to: place.to };
        await session.changePublishing(change, live.document, live.revision);
    } catch (error) {
        context.notify(error instanceof ChangeRefused ? say('text.merge-refused') : shown(error));
    }
}

/** Inserts a structure (a note, a table…) at the caret; a list or a quote is a paragraph kind. */
export function insertStructure(context: CommandContext, name: string) {
    if (name === 'list' || name === 'numbered-list' || name === 'quote')
        return paragraphKind(context, name);
    return editHere(context, STRUCTURES[name]!, 'input.vocabulary');
}

/** Marks the selected text as code: inline \verb, or a \verbatim of whole lines. */
export function markCode(context: CommandContext) {
    return editHere(context, plain(codeChanges), 'input.code');
}

/** Every paragraph the selection touches, on the page or in Source, made a heading of `level`
 * each, or all of them one list or one quote (EDITING "Paragraph kinds"): one native command, the
 * paragraphs' bytes kept, one Undo step. A caret on an empty line or in an empty paragraph makes
 * it an empty one, the caret in it. */
async function paragraphKind(context: CommandContext, kind: v.ParagraphKind, level = 1) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const { services } = context;
    const empty = v.emptyKind(services.source.text(), place.from, place.to, kind, level);
    if (empty && !empty.changes.length) return;
    if (empty) return editAt(context, place, empty.changes, empty.caret, 'input.vocabulary');
    const selection = services.input.selectionCommand(),
        live = services.session.current;
    if (!selection || !live) return context.notify(say('text.no-caret'));
    try {
        const change = {
            kind: 'paragraph-kind' as const,
            ...selection,
            paragraph: kind,
            ...(kind === 'heading' ? { level } : {}),
        };
        const old = services.source.text();
        await services.session.changePublishing(change, live.document, live.revision);
        // The page, when it held the caret, takes it back where the change left it.
        if (place.page) await caretBack(context, place, old);
    } catch (error) {
        context.notify(
            error instanceof ChangeRefused
                ? say('text.paragraph-kind-refused', { kind: KIND_NAMES[kind] })
                : shown(error),
        );
    }
}

const KIND_NAMES: Record<v.ParagraphKind, string> = {
    heading: 'a heading',
    list: 'a list',
    'numbered-list': 'a numbered list',
    quote: 'a quotation',
};

/** Makes every paragraph the selection touches a heading of `level`. */
export function heading(context: CommandContext, level: number) {
    return paragraphKind(context, 'heading', level);
}

/** Promotes (`step` -1) or demotes (+1) the heading at the caret by one level. */
export function headingStep(context: CommandContext, step: -1 | 1) {
    return editHere(
        context,
        plain((source, from, to) => headingStepChanges(source, from, to, step)),
        'input.heading',
    );
}

/** The selection a format command acts on, once typed input has landed and its states are
 * read; a string says why there is none. */
async function formatSelection({ services }: CommandContext) {
    const blocked = await settle(services, services.onPage() ? 'page' : 'queue');
    if (blocked) return blocked;
    const { input } = services;
    if (input.selectionKey() !== input.formatKey) await input.refreshFormats(true);
    const selection = input.selectionCommand();
    if (!selection || !input.selectionKey() || input.selectionKey() !== input.formatKey)
        return say('text.select-to-format');
    return selection;
}

/** Strong, Emphasis, Strike or Underline (wrappers 0 to 2 and 5) made or removed at the
 * selection, from the format states read for it; at the page's caret, for the text typed next. */
export async function toggleFormat(context: CommandContext, wrapper: number) {
    const { services, notify } = context;
    const { input, session } = services;
    ((globalThis as any).__trail ??= []).push(['format-pressed', performance.now() | 0, wrapper]);
    const selection = await formatSelection(context);
    ((globalThis as any).__trail ??= []).push(['format-selected', performance.now() | 0, typeof selection === 'string' ? selection : 'ok']);
    if (typeof selection === 'string') return notify(selection);
    const f = input.formats[wrapper]!,
        state = f.state === 2 ? 0 : 1;
    if (state ? !f.on : !f.off) return notify(formatRefusal(f.reason));
    const turned = input.turnAtCaret(wrapper, f);
    ((globalThis as any).__trail ??= []).push(['toggle', performance.now() | 0, wrapper, turned, JSON.stringify(selection)]);
    if (turned) return;
    await session.command('format', { ...selection, wrapper, state });
    input.formatKey = '';
    void input.refreshFormats();
}

/** Superscript or Subscript (LANGUAGE §12): the selection's state asked once, then the script
 * made or removed by the same native planner as Strong. */
export async function toggleScript(context: CommandContext, superscript: boolean) {
    const { services, notify } = context;
    const { input, session } = services;
    const blocked = await settle(services, services.onPage() ? 'page' : 'queue');
    if (blocked) return notify(blocked);
    const selection = input.selectionCommand(),
        wrapper = superscript ? 3 : 4,
        key = input.selectionKey(),
        current = session.current;
    if (!selection || !current || !key)
        return notify(
            say('text.select-for-script', { script: superscript ? 'superscript' : 'subscript' }),
        );
    const f = await session.ask(() => input.readFormat(wrapper), current);
    if (key !== input.selectionKey()) return;
    const state = f.state === 2 ? 0 : 1;
    if (state ? !f.on : !f.off) return notify(formatRefusal(f.reason));
    if (input.turnAtCaret(wrapper, f)) return;
    await session.command('format', { ...selection, wrapper, state });
    input.formatKey = '';
    void input.refreshFormats();
}
