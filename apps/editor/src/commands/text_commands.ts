// What the text commands do: structure, code and headings inserted at the caret on the page or
// in Source as one edit each, and formats made or removed at the selection by the native
// planner.
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import type { ParagraphKind } from '../edits/vocabulary_source';
import { also } from '../core/caret_formats';
import type { Mark } from '../state/slices';
import type { CommandContext } from './registry';
import { loadPart } from '../state/code_parts';
import { formatRefusal } from '../core/visual_formats';
import { ChangeRefused } from '../core/session_publishing';
import { say, shown } from '../messages/say';
import { settle } from './settle';
import type { Asked } from './structure_commands';
import { caretBack, dialogEdit, editAt, type Maker, plain, textPlace } from './text_place';
import { typeNext } from './typed_formats';

// The source edits these commands write load with the first command that writes one, as the
// structures do: the first view holds the commands, not their edits.
const vocabulary = () => loadPart(() => import('../edits/vocabulary_source'));
const headings = () => loadPart(() => import('../edits/heading_source'));

/** One edit at the caret the person works at, on the page or in Source, made by `make` from
 * the source text and the caret's range; it waits for typed input to land first. */
export async function editHere(context: CommandContext, make: Maker, userEvent: string) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    try {
        const made = make(context.services.source.text(), place.from, place.to);
        if (made) await editAt(context, place, made.changes, made.caret, userEvent, made.selectTo);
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
export async function insertStructure(context: CommandContext, name: string) {
    if (name === 'list' || name === 'numbered-list' || name === 'quote')
        return paragraphKind(context, name);
    const { session } = context.services;
    const document = session.current?.document;
    const { asking, structures } = await loadPart(() => import('./structure_commands'));
    if (session.current?.document !== document)
        return context.notify(say('editor.changed-meanwhile'));
    const asked = asking[name];
    if (asked) return askThenEdit(context, asked);
    return editHere(context, structures[name]!, 'input.vocabulary');
}

/** An insert that needs a value: the place is checked, the Ask dialog asks, and the answer is
 * written there in one edit, unless the document changed while the dialog was open. */
async function askThenEdit(context: CommandContext, asked: Asked) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const source = context.services.source.text();
    try {
        asked.check?.(source, place.from, place.to);
    } catch (error) {
        return context.notify(shown(error));
    }
    const edit = dialogEdit(context, place);
    context.events.emit('ask-value', {
        title: asked.title,
        label: asked.label,
        value: asked.value,
        action: asked.action,
        choose(answer) {
            edit((text, from, to) => asked.make(text, from, to, answer));
        },
    });
}

/** Marks the selected text as code: inline \verb, or a \verbatim of whole lines. */
export async function markCode(context: CommandContext) {
    const { codeChanges } = await loadPart(() => import('../edits/code_source'));
    return editHere(context, plain(codeChanges), 'input.code');
}

/** Every paragraph the selection touches, on the page or in Source, made a heading of `level`
 * each, or all of them one list or one quote (EDITING "Paragraph kinds"): one native command, the
 * paragraphs' bytes kept, one Undo step. Source's caret on an empty line, which is no paragraph
 * yet, writes an empty one there, the caret in it. */
async function paragraphKind(context: CommandContext, kind: ParagraphKind, level = 1) {
    const { emptyKind } = await vocabulary();
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const { services } = context;
    const empty = place.page
        ? null
        : emptyKind(services.source.text(), place.from, place.to, kind, level);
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

const KIND_NAMES: Record<ParagraphKind, string> = {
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
export async function headingStep(context: CommandContext, step: -1 | 1) {
    const { headingStepChanges } = await headings();
    return editHere(
        context,
        plain((source, from, to) => headingStepChanges(source, from, to, step)),
        'input.heading',
    );
}

/** Decrease or Increase level on the list item holding the caret (edits/list_level.ts). */
export async function listLevel(context: CommandContext, deeper: boolean) {
    const levels = await loadPart(() => import('../edits/list_level'));
    return editHere(
        context,
        (source, from, to) =>
            (deeper ? levels.increaseLevelChanges : levels.decreaseLevelChanges)(source, from, to),
        'input.vocabulary',
    );
}

/** The selection a format command acts on, once typed input has landed and its states are
 * read; null where there is none. */
async function formatSelection({ services }: CommandContext) {
    const { input } = services;
    if (input.selectionKey() !== input.formatKey) await input.refreshFormats(true);
    const selection = input.selectionCommand();
    return selection && input.selectionKey() && input.selectionKey() === input.formatKey
        ? selection
        : null;
}

/** A mark (Strong, Emphasis, Underline, Strike, a script: LANGUAGE §12) made or removed at the
 * selection, from the states read for it; at the page's caret, chosen for the text typed next. */
export async function toggleFormat(context: CommandContext, mark: Mark) {
    const { services, notify } = context;
    const { input, session } = services;
    const held = input.keyboard();
    const blocked = await settle(services, services.onPage() ? 'page' : 'queue');
    if (blocked) return notify(blocked);
    const selection = await formatSelection(context);
    if (!selection)
        return notify(
            mark === 'superscript' || mark === 'subscript'
                ? say('text.select-for-script', { script: mark })
                : say('text.select-to-format'),
        );
    const wrapper = WRAPPERS.indexOf(mark),
        f = input.formats[wrapper]!,
        on = f.state !== 2;
    if (input.caret()) {
        const why = await typeNext(context, (chosen) => also(chosen, { wrapper, on }), held);
        return why ? notify(why) : undefined;
    }
    if (on ? !f.on : !f.off) return notify(formatRefusal(f.reason));
    await session.command('format', { ...selection, wrapper, state: on ? 1 : 0 });
    input.formatKey = '';
    void input.refreshFormats();
}
