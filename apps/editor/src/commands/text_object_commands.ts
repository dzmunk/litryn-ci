// Objects written in text (EDITOR_APP "Objects in text"): their options read for a publication
// that paints one, one chosen as the selection's subject, its command shown in Source, and an
// option written, one Undo step. A change of `anchor` converts what the new anchor reads otherwise
// (the session's text_object_set).
import { refusal, say, shown } from '../messages/say';
import { currentTextObjects, inTextSubject, textObjectKey } from '../core/text_objects_reading';
import type { Outcome } from '../state/slices';
import { change, refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';

// The ui reads the objects shown through here.
export { inTextSubject, shownTextObjects, textObjectKey } from '../core/text_objects_reading';

const objects = (context: CommandContext) =>
    currentTextObjects(context.state(), context.services.session.current);

/** Reads the objects of the current publication; `false` when its pages paint none. */
async function readInText(context: CommandContext, arg?: unknown): Promise<Outcome> {
    try {
        await context.services.queries.textObjects(arg !== false);
        return { kind: 'ok' };
    } catch (error) {
        return refused(shown(error));
    }
}

/** Chooses the object `story figure` (once its publication's objects are read); '' clears. */
async function selectInText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const key = typeof arg === 'string' ? arg : '';
    if (!key) {
        context.services.selectInText(null);
        return { kind: 'ok' };
    }
    const read = await readInText(context);
    if (read.kind !== 'ok') return read;
    const o = objects(context)?.find((each) => textObjectKey(each) === key);
    const publication = context.services.session.current?.artifact?.publication ?? '';
    if (!o) return refused(say('editor.still-updating'));
    context.services.selectInText(inTextSubject(o, publication));
    return { kind: 'ok' };
}

/** Shows the selected object's command in Source; false when no object in text is selected. */
export function revealInText(context: CommandContext): boolean {
    const subject = context.state().selection.subject;
    if (subject.kind !== 'in-text') return false;
    const o = objects(context)?.find((each) => textObjectKey(each) === subject.key);
    if (!o) {
        context.notify(say('editor.still-updating'));
        return true;
    }
    context.services.showSource('source');
    context.services.source.show(o.source[0], o.source[1]);
    context.services.source.focus();
    return true;
}

/** One option of the object `key`: its name and its spelling, '' removing it. */
type TextObjectOption = { key: string; name: string; value: string };

function setInText(context: CommandContext, arg: unknown): Promise<Outcome> {
    const { key, name, value } = arg as TextObjectOption;
    const { session } = context.services;
    return change(context, async () => {
        // A field committed after another stands on the publication that one made.
        await context.services.queries.textObjects();
        const o = objects(context)?.find((each) => textObjectKey(each) === key);
        const live = session.current;
        if (!o || !live) throw refusal('editor.still-updating');
        await session.changePublishing(
            { kind: 'text-object-set', story: o.story, figure: o.figure, options: [[name, value]] },
            live.document,
            live.revision,
        );
    });
}

export const textObjectSpecs: readonly CommandSpec[] = [
    {
        id: 'object.read-in-text',
        label: 'Read Objects in Text',
        scope: 'application',
        run: readInText,
    },
    {
        id: 'object.select-in-text',
        label: 'Select Object in Text',
        scope: 'application',
        run: selectInText,
    },
    { id: 'object.set-in-text', label: 'Set Object Option', scope: 'application', run: setInText },
];
