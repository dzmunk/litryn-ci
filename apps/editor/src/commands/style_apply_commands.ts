// Giving text a named style (LANGUAGE §6): the Styles dock applies the style it lists to the
// page's selected text, to a whole story, or to the heading, list, item or figure at the caret,
// on the page or in Source, each one checked edit and one Undo step; at the page's caret the text
// typed next takes it (typed_formats.ts). The paragraph at the page's
// caret takes it through `paragraph.set-style`. The target is the one the page or the source
// holds when the command runs, once typed input has landed.
import { also, without } from '../core/caret_formats';
import { say, shown } from '../messages/say';
import type { PublishingChange } from '../protocol';
import type { Outcome } from '../state/slices';
import { settled } from './composition_commands';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { editAt, textPlace } from './text_place';
import { loadPart } from '../state/code_parts';
import { typeNext } from './typed_formats';

/** The style to give, with the document it was chosen in; '' takes an element's own style
 * away. */
type StyleChoice = { style: string; document: string };

const declared = (context: CommandContext, style: string) =>
    !!context.state().model.publishing?.graph.styles.some((s) => s.id === style);

/** The change `make` builds, sent at the current revision once typed input has landed; `none`
 * when '' (no style) is a choice. */
async function apply(
    context: CommandContext,
    { style, document }: StyleChoice,
    make: () => PublishingChange | string,
    none = false,
): Promise<Outcome> {
    if (style ? !declared(context, style) : !none) return refused(say('styles.choose-declared'));
    try {
        const blocked = await settled(context, document);
        if (blocked) return refused(blocked);
        const change = make();
        if (typeof change === 'string') return refused(change);
        const { session } = context.services;
        const live = session.current;
        if (!live) return refused(say('editor.no-document'));
        await session.changePublishing(change, live.document, live.revision);
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** The page's selected text, as a `\format(style){…}` around it; at its caret the text typed next
 * there, '' taking away the style chosen for it. */
async function styleText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const choice = arg as StyleChoice;
    const { style, document } = choice;
    const blocked = await settled(context, document);
    if (blocked) return refused(blocked);
    if (context.services.input.caret() && (!style || declared(context, style))) {
        const why = await typeNext(context, (chosen) =>
            style ? also(chosen, { style }) : without(chosen, 'style'),
        );
        return why ? refused(why) : { kind: 'ok' };
    }
    return apply(context, choice, () => {
        const { services } = context;
        const selection = services.onPage() ? services.input.selectionCommand() : null;
        if (!selection?.visual || selection.target[8] === selection.target[9])
            return say('styles.select-text');
        return { kind: 'text-style', target: selection.target, style: choice.style };
    });
}

/** The story of the page's caret, else of the selected text frame, else the one the session
 * shows (Show story), else the only story. */
export function storyOf(context: CommandContext): string | null {
    const graph = context.state().model.publishing?.graph;
    if (!graph) return null;
    const known = (id: string | null | undefined) =>
        id && graph.stories.some((s) => s.id === id) ? id : null;
    const subject = context.state().selection.subject;
    const frame =
        subject.kind === 'object' ? graph.frames.find((f) => f.id === subject.key) : undefined;
    return (
        known(context.services.input.selectionStory()) ??
        known(frame && graph.stories[frame.story]?.id) ??
        known(context.services.session.current?.selectedStory) ??
        (graph.stories.length === 1 ? graph.stories[0]!.id : null)
    );
}

/** Every paragraph of a story, through its owner's `text-style:`, the style its text starts
 * in; '' takes the story's style away. */
function styleStory(context: CommandContext, arg: unknown) {
    const choice = arg as StyleChoice;
    return apply(
        context,
        choice,
        () => {
            const story = storyOf(context);
            if (!story) return say('styles.no-story');
            return { kind: 'story-style', story, style: choice.style };
        },
        true,
    );
}

/** The edit giving `style` to the heading, list, item or figure whose header holds the caret, or
 * else whose body does (the page's caret is always in a body). */
function elementEdit(
    { elementStyleChanges, enclosingHeader }: typeof import('../edits/heading_source'),
    source: string,
    from: number,
    to: number,
    style: string,
) {
    try {
        return elementStyleChanges(source, from, to, style);
    } catch (error) {
        const at = enclosingHeader(source, from, ['heading', 'list', 'item', 'figure']);
        if (at < 0) throw error;
        return elementStyleChanges(source, at + 1, at + 1, style);
    }
}

/** The own `style:` of the heading, list, item or figure at the caret, on the page or in
 * Source; '' takes it away. */
async function styleElement(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { style, document } = arg as StyleChoice;
    if (style && !declared(context, style)) return refused(say('styles.choose-declared'));
    const blocked = await settled(context, document);
    if (blocked) return refused(blocked);
    // The heading edits load with the first style given to an element.
    const headings = await loadPart(() => import('../edits/heading_source'));
    const place = await textPlace(context);
    if (typeof place === 'string') return refused(place);
    try {
        const source = context.services.source.text();
        const changes = elementEdit(headings, source, place.from, place.to, style);
        if (changes.length) await editAt(context, place, changes, undefined, 'input.heading');
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

export const styleApplySpecs: readonly CommandSpec[] = [
    {
        id: 'text.set-style',
        label: 'Apply Style to Selected Text',
        scope: 'application',
        shows: false,
        turn: 'waits',
        run: (context, arg) => context.services.input.choosing(() => styleText(context, arg)),
    },
    {
        id: 'story.set-style',
        label: 'Apply Style to Story',
        scope: 'application',
        shows: false,
        turn: 'waits',
        run: styleStory,
    },
    {
        id: 'element.set-style',
        label: 'Apply Style to Heading, List or Figure',
        scope: 'application',
        shows: false,
        turn: 'waits',
        run: styleElement,
    },
];
