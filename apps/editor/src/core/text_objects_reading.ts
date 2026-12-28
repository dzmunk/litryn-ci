// The objects written in text (the `model` slice's `textObjects`, EDITOR_APP "Objects in text"):
// each drawn shape, group, bare image, artwork use or visual call standing in a story's text, with
// its page and the options Properties writes, and direct Contents and Endnotes commands; and apart,
// each object a call made there or another file of the book writes. Read through the session's slot
// from the last publication of the current revision, once per document, revision and publication, and
// written only while all three are still current. Loaded when the objects are first wanted
// (queries.ts).
import type {
    InTextSubject,
    MadeObject,
    MadeSubject,
    ModelKey,
    ModelState,
    TextObject,
} from '../state/slices';
import type { Writer } from '../state/store';
import type { SessionService } from './session';
import { generatedList, inTextSubject, madeSubject, textObjectKey } from './text_objects';

/** The object in text chosen, by its key (null when none is), and its subject's setter. */
export interface ChosenInText {
    key(): string | null;
    follow(o: InTextSubject | MadeSubject | null): void;
}

/** An object as the session lists it: one a call made or another file of the book writes is
 * `generated`, with the place of its call where this file writes that, or else the file. */
type Listed =
    | (TextObject & { generated?: undefined })
    | (Omit<MadeObject, 'source' | 'file'> & { generated: true } & (
              | { source: [number, number] }
              | { file: string }
          ));

/** Keep objects the open file can edit apart from ones it can only show. */
function listed(reply: string) {
    const objects: TextObject[] = [];
    const made: MadeObject[] = [];
    for (const o of (JSON.parse(reply) as { objects: Listed[] }).objects)
        if (!o.generated) objects.push(o);
        else {
            const { story, figure, page, command } = o;
            const source = 'source' in o ? o.source : null;
            const file = 'file' in o ? o.file : '';
            made.push({ story, figure, page, command, source, file });
        }
    return { objects, made };
}

interface TextObjectsDeps {
    session: Pick<SessionService, 'current' | 'pending' | 'queryTextObjects'>;
    model: Writer<ModelState>;
    chosen: ChosenInText;
}

const sameKey = (a: ModelKey, b: ModelKey) =>
    a.document === b.document && a.revision === b.revision && a.publication === b.publication;

/** Reads the objects of the publication now, unless read for it already; a read under way for it
 * is the one awaited. Without an explicit request from Layers or a selection a page
 * painting no drawings needs no reading. */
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
        held = { key, asked: true };
        const { objects, made } = listed(reply.objects);
        write(key, objects, made);
    }
    // A drawing follows its box. A list has no box, and its occurrence number can
    // name a drawing after completion. Never carry that choice to a new publication.
    let previous: readonly TextObject[] = [];
    function write(key: ModelKey, objects: TextObject[], made: MadeObject[] = []) {
        const before = previous;
        previous = objects;
        deps.model.set({ textObjects: { key, objects, made } });
        const chosen = deps.chosen.key();
        if (chosen === null) return;
        const prior = before.find((each) => textObjectKey(each) === chosen);
        const o = objects.find((each) => textObjectKey(each) === chosen);
        const madeOne = made.find((each) => textObjectKey(each) === chosen);
        deps.chosen.follow(
            o && !generatedList(o) && !(prior && generatedList(prior))
                ? inTextSubject(o, key.publication)
                : madeOne
                  ? madeSubject(madeOne, key.publication)
                  : null,
        );
    }
    return function textObjects(painted = true): Promise<void> {
        const key = now();
        const same = !!key && !!held && sameKey(key, held.key) && (held.asked || !painted);
        if (!key || same || deps.session.pending.length) return Promise.resolve();
        if (!painted) {
            held = { key, asked: false };
            write(key, []);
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
