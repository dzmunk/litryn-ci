// The objects written in text (the `model` slice's `textObjects`, EDITOR_APP "Objects in text"):
// each drawn shape, group, bare image, artwork use or visual call standing in a story's text, with
// its page and the options Properties writes. Read through the session's slot from the last
// publication of the current revision, once per document, revision and publication, and written
// only while all three are still current.
import type { EditorState, InTextSubject, ModelKey, ModelState, TextObject } from '../state/slices';
import type { Store } from '../state/store';
import type { Writer } from '../state/store';
import type { SessionService } from './session';

interface TextObjectsDeps {
    session: Pick<SessionService, 'current' | 'pending' | 'queryTextObjects'>;
    model: Writer<ModelState>;
}

const sameKey = (a: ModelKey, b: ModelKey) =>
    a.document === b.document && a.revision === b.revision && a.publication === b.publication;

/** Reads the objects of the publication now, unless read for it already; a read under way for it
 * is the one awaited. A publication painting none (as far as its pages are painted) has none, and
 * is asked once a page paints one. */
export function textObjectsReader(deps: TextObjectsDeps) {
    // The key last written, and whether it was asked (or held none, unasked).
    let held: { key: ModelKey; asked: boolean } | null = null;
    let asking: { key: ModelKey; read: Promise<void> } | null = null;
    const now = (): ModelKey | null => {
        const current = deps.session.current;
        return current
            ? {
                  document: current.document,
                  revision: current.revision,
                  publication: current.artifact?.publication ?? '',
              }
            : null;
    };
    async function read(key: ModelKey) {
        const reply = await deps.session.queryTextObjects(key.document, key.revision);
        const after = now();
        if (reply.status || !reply.objects || !after || !sameKey(key, after)) return;
        const objects = (JSON.parse(reply.objects) as { objects: TextObject[] }).objects;
        held = { key, asked: true };
        deps.model.set({ textObjects: { key, objects } });
    }
    return function textObjects(painted = true): Promise<void> {
        const key = now();
        const same = !!key && !!held && sameKey(key, held.key) && (held.asked || !painted);
        if (!key || same || deps.session.pending.length) return Promise.resolve();
        if (!painted) {
            held = { key, asked: false };
            deps.model.set({ textObjects: { key, objects: [] } });
            return Promise.resolve();
        }
        if (asking && sameKey(key, asking.key)) return asking.read;
        const reading = { key, read: read(key) };
        asking = reading;
        return reading.read.finally(() => {
            if (asking === reading) asking = null;
        });
    };
}

/** `story figure`: the subject's key, and the canvas's `data-object`. */
export const textObjectKey = (o: Pick<TextObject, 'story' | 'figure'>) => `${o.story} ${o.figure}`;

/** The objects read for the session's document, revision and publication `live`, or null. */
export function currentTextObjects(
    state: Pick<EditorState, 'model'>,
    live: { document: string; revision: string; artifact?: { publication: string } | null } | null,
): readonly TextObject[] | null {
    const read = state.model.textObjects;
    return read &&
        live &&
        read.key.document === live.document &&
        read.key.revision === live.revision &&
        read.key.publication === (live.artifact?.publication ?? '')
        ? read.objects
        : null;
}

// The native drawing commands' names start capitalized as a kind; an artwork's or a command's
// stands as written.
const DRAWN = new Set(['rectangle', 'ellipse', 'line', 'polygon', 'path', 'group', 'image']);

/** The object as the selection's subject, read under `publication`. */
export function inTextSubject(o: TextObject, publication: string): InTextSubject {
    const what = DRAWN.has(o.command)
        ? o.command.charAt(0).toUpperCase() + o.command.slice(1)
        : o.command;
    return { kind: 'in-text', key: textObjectKey(o), what, page: o.page + 1, publication };
}

/** Keeps the selected object in text that of each new reading: the same `story figure` read again,
 * or none when that reading has no such object. */
export function followInText(store: Store<EditorState>, select: (o: InTextSubject | null) => void) {
    store.watch(
        (s) => s.model.textObjects,
        (read) => {
            const subject = store.get().selection.subject;
            if (subject.kind !== 'in-text' || !read) return;
            const o = read.objects.find((each) => textObjectKey(each) === subject.key);
            select(o ? inTextSubject(o, read.key.publication) : null);
        },
    );
}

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
