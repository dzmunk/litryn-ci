// The commands on one object written in text (EDITOR_APP "Objects in text"), loaded with the first
// one chosen: one chosen as the selection's subject once its publication's objects are read, its
// command shown in Source, and an option written, one Undo step. A change of `anchor` converts
// what the new anchor reads otherwise (the session's text_object_set).
import { refusal, say, shown } from '../messages/say';
import {
    generatedList,
    currentTextObjects,
    inTextSubject,
    textObjectKey,
} from '../core/text_objects_reading';
import { lineInGroup, type LineMove } from '../edits/line_group';
import type { Outcome } from '../state/slices';
import { change, refused } from './property_commands';
import type { CommandContext } from './registry';
import { showOnPage } from './text_place';

// The ui reads the objects shown through here.
export {
    generatedList,
    inTextSubject,
    shownTextObjects,
    textObjectKey,
} from '../core/text_objects_reading';

const objects = (context: CommandContext) =>
    currentTextObjects(context.state(), context.services.session.current);

/** Chooses the object `story figure` (once its publication's objects are read); '' clears. */
export async function selectInText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const key = typeof arg === 'string' ? arg : '';
    if (!key) {
        context.services.selectInText(null);
        return { kind: 'ok' };
    }
    try {
        await context.services.queries.textObjects();
    } catch (error) {
        return refused(shown(error));
    }
    const o = objects(context)?.find((each) => textObjectKey(each) === key);
    const publication = context.services.session.current?.artifact?.publication ?? '';
    if (!o) return refused(say('editor.still-updating'));
    context.services.selectInText(inTextSubject(o, publication));
    return { kind: 'ok' };
}

/** Chooses no object in text; given the object `after` (Escape on its handle), the page's caret
 * goes to the text it is written in: just after its call, past the calls of objects written right
 * after it, or else just before it. */
export async function leaveInText(context: CommandContext, after: unknown): Promise<Outcome> {
    const key = typeof after === 'string' ? after : '';
    if (key)
        try {
            await context.services.queries.textObjects();
        } catch {
            // Unread, the objects give no place: the caret stays where it is.
        }
    const all = (key && objects(context)) || [];
    const o = all.find((each) => textObjectKey(each) === key);
    context.services.selectInText(null);
    if (!o) return { kind: 'ok' };
    let end = o.source[1];
    for (let next = o; next; ) {
        next = all.find((each) => each.source[0] === end)!;
        if (next) end = next.source[1];
    }
    for (const at of [end, o.source[0]]) if (await showOnPage(context, at, at)) break;
    return { kind: 'ok' };
}

/** Shows the selected object's command in Source. */
export function revealInText(context: CommandContext, key: string) {
    const o = objects(context)?.find((each) => textObjectKey(each) === key);
    if (!o) {
        context.notify(say('editor.still-updating'));
        return;
    }
    context.services.showSource('source');
    context.services.source.show(o.source[0], o.source[1]);
    context.services.source.focus();
}

/** One option of the object `key`: its name and its spelling, '' removing it. */
type TextObjectOption = { key: string; document: string; name: string; value: string };

export function setInText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { key, document, name, value } = arg as TextObjectOption;
    const { session } = context.services;
    return change(context, async () => {
        // A field committed after another stands on the publication that one made.
        await context.services.queries.textObjects();
        const o = objects(context)?.find((each) => textObjectKey(each) === key);
        const live = session.current;
        if (!o || !live || live.document !== document || generatedList(o))
            throw refusal('editor.still-updating');
        if (o.command === 'figure') {
            if (
                !o.figureFields ||
                !(
                    name === 'anchor' ||
                    name === 'align' ||
                    name === 'span' ||
                    name === 'width' ||
                    name === 'height' ||
                    name === 'alt'
                )
            )
                throw refusal('editor.still-updating');
            return void (await session.changePublishing(
                { kind: 'figure-set', figure: o.figureFields.ordinal, field: name, value },
                live.document,
                live.revision,
            ));
        }
        await session.changePublishing(
            { kind: 'text-object-set', story: o.story, figure: o.figure, options: [[name, value]] },
            live.document,
            live.revision,
        );
    });
}

/** A free line dragged where written alone it would not stand (across, down, up or left of its
 * start): its command, on the revision the drag was made on, held in a group sized to it
 * (edits/line_group.ts), one Undo step. */
export function lineInText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { key, document, revision, move } = arg as {
        key: string;
        document: string;
        revision: string;
        move: LineMove;
    };
    const { session, queries, source } = context.services;
    return change(context, async () => {
        await queries.textObjects();
        const o = objects(context)?.find((each) => textObjectKey(each) === key);
        const live = session.current;
        if (!o || o.command !== 'line' || live?.document !== document || live.revision !== revision)
            throw refusal('editor.still-updating');
        const written = lineInGroup(source.text().slice(o.source[0], o.source[1]), move);
        source.edit(
            [{ from: o.source[0], to: o.source[1], insert: written }],
            undefined,
            'input.vocabulary',
        );
        context.services.selectInText(null);
    });
}

/** Delete only the object at the key on the publication the key was pressed on. */
export function deleteInText(
    context: CommandContext,
    arg: unknown,
    document: string,
    revision: string,
    publication: string,
): Promise<Outcome> {
    const { session, queries } = context.services;
    return change(context, async () => {
        await queries.textObjects();
        const o = objects(context)?.find((each) => textObjectKey(each) === arg);
        const live = session.current;
        if (
            !o ||
            live?.document !== document ||
            live.revision !== revision ||
            live.artifact?.publication !== publication
        )
            throw refusal('editor.still-updating');
        await session.changePublishing(
            { kind: 'text-object-delete', story: o.story, figure: o.figure, publication },
            document,
            revision,
        );
        context.services.selectInText(null);
    });
}
