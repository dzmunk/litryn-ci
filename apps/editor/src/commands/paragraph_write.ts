// The paragraph a command on the caret's paragraph writes on (paragraph_settings.ts): the one the
// caret is in as the command is given, so that a field left by a press elsewhere writes on the
// paragraph it was shown for, ahead of what is typed after the press. Where typed input has still
// to land, it is the one the caret is in then, its settings read there first.
import type { CompositionState, PublishingChange } from '../protocol';
import type { Outcome, ParagraphReading } from '../state/slices';
import { say, shown } from '../messages/say';
import { ChangeRefused } from '../core/session_publishing';
import { settled } from './composition_commands';
import { refused } from './property_commands';
import type { CommandContext } from './registry';

/** The reading of the caret's paragraph, null while it is on its way. */
export type Reading = ParagraphReading | null;

/** The reading of the paragraph the caret is in now, on the page or in Source, if it is read. */
export const here = (context: CommandContext): Reading => context.services.queries.paragraphHeld();

/** Whether `reading` is still of the page shown: nothing typed has landed since. */
function stands({ services }: CommandContext, reading: Reading) {
    const { current } = services.session;
    return (
        reading?.revision === current?.revision &&
        reading?.publication === (current?.artifact?.publication ?? '')
    );
}

/** The paragraph a command given at `given` writes on, as the page's target (the one Source's
 * caret maps to), with its settings, or why there is none. */
async function caretParagraph(
    context: CommandContext,
    document: string,
    given: Reading,
    many: boolean,
): Promise<{ target: string[]; state: CompositionState } | string> {
    const blocked = await settled(context, document);
    if (blocked) return blocked;
    const { input, queries } = context.services;
    let at = given;
    if (!stands(context, at)) {
        if (!input.selectionCommand()) return say('text.no-caret');
        await queries.paragraph();
        at = here(context);
    }
    if (!at?.state || !at.place) return say('paragraph.unread');
    if (at.state.paragraphs !== 1 && !many) return say('paragraph.select-one');
    return { target: [...at.place], state: at.state };
}

interface Writing {
    /** May refuse the change against the paragraph's settings first. */
    check?: (state: CompositionState) => string | null;
    /** What a change the session refuses without a reason is refused with. */
    reason?: string;
    /** On every paragraph the selection touches (EDITING "Properties over a selection"). */
    many?: boolean;
}

/** The change `make` builds for the paragraph the caret was in as the command was `given`, made at
 * the current revision. */
export async function write(
    context: CommandContext,
    document: string,
    given: Reading,
    make: (target: string[]) => PublishingChange,
    { check, reason, many = false }: Writing = {},
): Promise<Outcome> {
    try {
        const at = await caretParagraph(context, document, given, many);
        if (typeof at === 'string') return refused(at);
        const barred = check?.(at.state);
        if (barred) return refused(barred);
        const { session } = context.services;
        const live = session.current;
        if (!live) return refused(say('editor.no-document'));
        await session.changePublishing(make(at.target), live.document, live.revision);
        return { kind: 'ok' };
    } catch (error) {
        return refused(error instanceof ChangeRefused && reason ? reason : shown(error));
    }
}

/** As write, on every paragraph the selection touches. */
export const writeEach = (
    context: CommandContext,
    document: string,
    given: Reading,
    make: (target: string[]) => PublishingChange,
    more?: Writing,
) => write(context, document, given, make, { ...more, many: true });
