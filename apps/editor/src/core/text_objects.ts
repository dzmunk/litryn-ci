// An object written in text, or made there by a call, as the reading lists it
// (text_objects_reading.ts): its key, its subject, and the reading while it is of the document,
// revision and publication asked for.
import type {
    EditorState,
    InTextSubject,
    MadeObject,
    MadeSubject,
    TextObject,
} from '../state/slices';

/** `story figure`: the subject's key, and the canvas's `data-object`. */
export const textObjectKey = (o: Pick<TextObject, 'story' | 'figure'>) => `${o.story} ${o.figure}`;

type Live = { document: string; revision: string; artifact?: { publication: string } | null };

/** The reading for the session's document, revision and publication `live`, or null. */
function currentReading(state: Pick<EditorState, 'model'>, live: Live | null) {
    const read = state.model.textObjects;
    return read &&
        live &&
        read.key.document === live.document &&
        read.key.revision === live.revision &&
        read.key.publication === (live.artifact?.publication ?? '')
        ? read
        : null;
}

/** The objects read for the session's document, revision and publication `live`, or null. */
export function currentTextObjects(
    state: Pick<EditorState, 'model'>,
    live: Live | null,
): readonly TextObject[] | null {
    return currentReading(state, live)?.objects ?? null;
}

/** The objects calls made, read for `live` as currentTextObjects reads, or null. */
export function currentMade(
    state: Pick<EditorState, 'model'>,
    live: Live | null,
): readonly MadeObject[] | null {
    const read = currentReading(state, live);
    return read ? (read.made ?? []) : null;
}

// The native drawing commands' names start capitalized as a kind; an artwork's or a command's
// stands as written.
const NATIVE = new Set([
    'contents',
    'endnotes',
    'figure',
    'rectangle',
    'ellipse',
    'line',
    'polygon',
    'path',
    'group',
    'image',
]);

/** Only the list's command is a subject. Its generated entries have no object fields. */
export function generatedList(o: TextObject) {
    return o.command === 'contents' || o.command === 'endnotes';
}

/** The object as the selection's subject, read under `publication`. */
export function inTextSubject(o: TextObject, publication: string): InTextSubject {
    const what = NATIVE.has(o.command)
        ? o.command.charAt(0).toUpperCase() + o.command.slice(1)
        : o.command;
    return { kind: 'in-text', key: textObjectKey(o), what, page: o.page + 1, publication };
}

/** An object the document's file does not write itself as the selection's subject, read under
 * `publication`. */
export const madeSubject = (o: MadeObject, publication: string): MadeSubject => ({
    kind: 'made',
    key: textObjectKey(o),
    what: o.command,
    source: o.source,
    file: o.file,
    page: o.page + 1,
    publication,
});

/** The objects read for the document, revision and publication the store shows, or null. */
export function shownTextObjects(
    state: Pick<EditorState, 'model' | 'session' | 'publication'>,
): readonly TextObject[] | null {
    const read = state.model.textObjects;
    return read &&
        read.key.document === state.session.document &&
        read.key.revision === state.session.revision &&
        read.key.publication === state.publication.id
        ? read.objects
        : null;
}
