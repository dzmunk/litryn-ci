// The commands on one object written in text (EDITOR_APP "Objects in text"), loaded with the first
// one chosen: one chosen as the selection's subject once its publication's objects are read, its
// command shown in Source, and an option written, one Undo step. A change of `anchor` converts
// what the new anchor reads otherwise (the session's text_object_set).
import { refusal, say, shown } from '../messages/say';
import {
    generatedList,
    currentMade,
    currentTextObjects,
    inTextSubject,
    madeSubject,
    textObjectKey,
} from '../core/text_objects';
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
} from '../core/text_objects';

const objects = (context: CommandContext) =>
    currentTextObjects(context.state(), context.services.session.current);
/** The object the document's file does not write itself that the key `key` names, as read for the
 * publication now. */
const madeObject = (context: CommandContext, key: string) =>
    currentMade(context.state(), context.services.session.current)?.find(
        (each) => textObjectKey(each) === key,
    );

// The latest choice asked of each session's services: one still waiting for its publication gives
// way to any asked after it.
const latest = new WeakMap<object, number>();
const ask = (context: CommandContext) => {
    const ticket = (latest.get(context.services) ?? 0) + 1;
    latest.set(context.services, ticket);
    return () => latest.get(context.services) === ticket;
};

/** An object asked for by its key: one the editor offers the person, while they have chosen nothing
 * else (`wanted`), or one pressed where the page paints it (`painted`). */
type Asked = { key: string; wanted?: () => boolean; painted?: boolean };

/** Chooses the object `story figure`, written or made by a call, once the objects of the
 * publication shown are read; '' clears. One asked while a change or a publication is on its way
 * waits for it, the session settled, and is read again there: refused only when the publication it
 * settled on holds no such object, or gives none; one pressed on the page with no entry at all is
 * said to be the document's own. A choice asked after it, or a leave, takes its place, as what the
 * person does meanwhile takes that of one offered. */
export async function selectInText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const asked = arg && typeof arg === 'object' ? (arg as Asked) : null;
    const key = asked ? asked.key : typeof arg === 'string' ? arg : '';
    const { services } = context;
    const latest = ask(context);
    const still = () => latest() && (asked?.wanted?.() ?? true);
    if (!key) {
        services.selectInText(null);
        return { kind: 'ok' };
    }
    for (let seen = ''; ; ) {
        try {
            await services.queries.textObjects();
        } catch (error) {
            return refused(shown(error));
        }
        if (!still()) return { kind: 'ok' };
        const live = services.session.current;
        const read = objects(context);
        if (read) {
            const o = read.find((each) => textObjectKey(each) === key);
            const made = o ? undefined : madeObject(context, key);
            const publication = live?.artifact?.publication ?? '';
            if (o) services.selectInText(inTextSubject(o, publication));
            else if (made) services.selectInText(madeSubject(made, publication));
            else if (asked?.painted) context.notify(say('canvas.made-by-document'));
            else return refused(say('canvas.object-gone'));
            return { kind: 'ok' };
        }
        const now = live
            ? `${live.document} ${live.revision} ${live.artifact?.publication ?? ''}`
            : '';
        if (now === seen) return refused(say('editor.still-updating'));
        seen = now;
        try {
            await services.session.settled();
        } catch (error) {
            return refused(shown(error));
        }
        if (!still()) return { kind: 'ok' };
    }
}

/** Chooses no object in text; given the object `after` (Escape on its handle), the page's caret
 * goes to the text it is written in: just after its call, past the calls of objects written right
 * after it, there or on the lines below, or else just before it. */
export async function leaveInText(context: CommandContext, after: unknown): Promise<Outcome> {
    const key = typeof after === 'string' ? after : '';
    ask(context);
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
    const text = context.services.source.text();
    /** Where the text goes on after `at`: there, or on a line below. */
    const on = (at: number) => at + (/^[ \t]*[\r\n]\s*/.exec(text.slice(at))?.[0].length ?? 0);
    let end = o.source[1];
    for (let next: typeof o | undefined = o; next; ) {
        next = all.find((each) => each.source[0] === end || each.source[0] === on(end));
        if (next) end = next.source[1];
    }
    for (const at of [end, on(end), o.source[0]]) if (await showOnPage(context, at, at)) break;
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

/** Puts the caret in Source into the empty label just written on the line `key`. */
export async function typeLabel(context: CommandContext, key: string): Promise<Outcome> {
    const { source, session, queries, showSource } = context.services;
    try {
        await session.settled();
        await queries.textObjects();
    } catch (error) {
        return refused(shown(error));
    }
    const o = objects(context)?.find((each) => textObjectKey(each) === key);
    const label = o
        ? source
              .text()
              .slice(...o.source)
              .lastIndexOf('{}')
        : -1;
    if (!o || label < 0) return refused(say('editor.still-updating'));
    showSource('source');
    source.show(o.source[0] + label + 1, o.source[0] + label + 1);
    source.focus();
    return { kind: 'ok' };
}

/** Shows in Source the call that made the object `key`: its file said instead where another file
 * of the book writes it. */
export function revealMade(context: CommandContext, key: string) {
    const o = madeObject(context, key);
    if (!o) return context.notify(say('editor.still-updating'));
    if (!o.source) return context.notify(say('canvas.in-other-file', { file: o.file }));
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
        await session.changePublishing(
            { kind: 'text-object-set', story: o.story, figure: o.figure, options: [[name, value]] },
            live.document,
            live.revision,
        );
    });
}

/** `align` of the object written at `source`, which the Outline shows chosen: it is then the
 * object chosen. */
export async function alignOutlined(
    context: CommandContext,
    source: readonly [number, number],
    value: string,
): Promise<Outcome> {
    await context.services.queries.textObjects();
    const o = objects(context)?.find((each) => each.source.join() === source.join());
    const document = context.services.session.current?.document;
    if (!o || !document) return refused(say('text.no-caret'));
    const key = textObjectKey(o);
    const outcome = await setInText(context, { key, document, name: 'align', value });
    return outcome.kind === 'ok' ? selectInText(context, key) : outcome;
}

/** A free line dragged where written alone it would not stand (across, down, up or left of its
 * start): its command, on the revision the drag was made on, held in a group sized to it
 * (edits/line_group.ts), one Undo step. The group's call starts where the line's did, which the
 * edit's acknowledgement names, so it is chosen once read (`object-written`). */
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
            false,
            o.source[0],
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
        const made = !o && typeof arg === 'string' && madeObject(context, arg);
        if (made)
            throw made.source
                ? refusal('canvas.made-object')
                : refusal('canvas.in-other-file', { file: made.file });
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
