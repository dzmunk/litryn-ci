// What the text commands do: what Insert puts in, paragraph kinds, levels and formats, which the
// session makes at the caret or selection on the page or in Source.
import { WRAPPERS } from '../../host/protocol_constants.mjs';
import { also } from '../core/caret_formats';
import type { Mark } from '../state/slices';
import type { CommandContext } from './registry';
import { loadPart } from '../state/code_parts';
import { formatRefusal } from '../core/visual_formats';
import { say } from '../messages/say';
import type { LevelOf, ParagraphKind } from '../protocol';
import { settle } from './settle';
import { type Place, selectedEdit, textPlace } from './text_place';
import { typeNext } from './typed_formats';

/** Puts an item of the Insert menu (a note, a table…) into the text at the caret. */
export async function insertStructure(context: CommandContext, name: string) {
    const { session } = context.services;
    const document = session.current?.document;
    const { insertItem } = await loadPart(() => import('./structure_commands'));
    if (session.current?.document !== document)
        return context.notify(say('editor.changed-meanwhile'));
    return insertItem(context, name);
}

/** Every paragraph the selection touches, on the page or in Source, made a heading of `level` or
 * body text each, or all of them one list or one quote (EDITING "Paragraph kinds"): one native
 * command, the paragraphs' bytes kept, one Undo step. */
export async function paragraphKind(context: CommandContext, kind: ParagraphKind, level = 1) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    const refused = kindRefusal(kind);
    const change = { paragraph: kind, ...(kind === 'heading' ? { level } : {}) };
    await selectedEdit(
        context,
        place,
        (selected) => ({ kind: 'paragraph-kind', ...selected, ...change }),
        refused,
    );
}

const KIND_NAMES: Record<ParagraphKind, string> = {
    heading: 'a heading',
    list: 'a list',
    'numbered-list': 'a numbered list',
    quote: 'a quotation',
    body: 'body text',
};

export const kindRefusal = (kind: ParagraphKind) =>
    say('text.paragraph-kind-refused', { kind: KIND_NAMES[kind] });

/** The session's answer to one level in (`deeper`) or out for what the selection, which stands at
 * `place`, holds `of` lists' items and headings (EDITING "Levels"). */
export const levelEdit = (context: CommandContext, place: Place, of: LevelOf, deeper: boolean) =>
    selectedEdit(context, place, (selected) => ({
        kind: 'paragraph-level',
        ...selected,
        of,
        deeper,
    }));

/** One level in (`deeper`) or out for the items of lists and the headings selected, or for headings
 * alone. */
export async function changeLevel(context: CommandContext, of: LevelOf, deeper: boolean) {
    const place = await textPlace(context);
    if (typeof place === 'string') return context.notify(place);
    await levelEdit(context, place, of, deeper);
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

export const selectForFormat = (mark: Mark) =>
    mark === 'superscript' || mark === 'subscript'
        ? say('text.select-for-script', { script: mark })
        : say('text.select-to-format');

/** A mark (Strong, Emphasis, Underline, Strike, a script: LANGUAGE §12) made or removed at the
 * selection, from the states read for it; at the page's caret, chosen for the text typed next. */
export async function toggleFormat(context: CommandContext, mark: Mark) {
    const { services, notify } = context;
    const { input, session } = services;
    const held = input.keyboard();
    const blocked = await settle(services, services.onPage() ? 'page' : 'laid');
    if (blocked) return notify(blocked);
    const selection = await formatSelection(context);
    if (!selection) return notify(selectForFormat(mark));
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
