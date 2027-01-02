// The query results the panels read (docs/EDITOR_APP.md "One state owner", the `model` slice): each
// is read through the session's slot and written with the document, revision, library generation
// and, where needed, publication it was read under, only while those are still current. A panel
// reads the slice; it never asks the session itself.
import type { CompositionState, TypedFormat } from '../protocol';
import type { Answers } from '../replies';
import type { CompositionReading, ModelKey, ModelState, ParagraphReading } from '../state/slices';
import { modelKey, sameModel, sameSources } from './model_key';
import { say, shown } from '../messages/say';
import { withAmounts } from './amounts_reading';
import type { Writer } from '../state/store';
import type { ParagraphPage, ParagraphReader, ParagraphReadingDeps } from './paragraph_reading';
import type { SessionService } from './session';
import { sourceBytes, styleReader, stylesWritten } from './style_reading';
import type { ChosenInText } from './text_objects_reading';
import { heldPart, loadPart } from '../state/code_parts';

interface QueriesDeps {
    session: Pick<
        SessionService,
        | 'current'
        | 'pending'
        | 'queryPublishing'
        | 'queryComposition'
        | 'queryParagraph'
        | 'queryStyle'
        | 'queryGiven'
        | 'queryLibraries'
        | 'queryTextObjects'
    >;
    page: ParagraphPage;
    model: Writer<ModelState>;
    /** The object in text chosen, kept that of each reading of the objects. */
    chosen: ChosenInText;
}

export interface QueriesService {
    /** Reads the publishing graph; a current, accepted graph becomes the slice's. */
    publishing(): Promise<Answers['publishing-state']>;
    /** The document's composition settings at the current revision: the reading already held
     * for it, or a new one, written to the slice while that revision is current. Null when the
     * reading was refused or the revision moved meanwhile. */
    composition(): Promise<CompositionState | null>;
    /** The typography of the page's text selection at the current revision and publication:
     * the reading held for that selection, or a new one, written to the slice while all three
     * are current. Null without a page selection, while input is unfinished, or when the
     * reading was refused or overtaken. */
    paragraph(): Promise<CompositionState | null>;
    /** The reading held for the current selection, or null. A write targets its `place`. */
    paragraphHeld(): ParagraphReading | null;
    /** The page's caret was shown: the paragraph it is in is read again at once when the caret
     * moved to another paragraph, and once typing rests while it stays in the same one; the last
     * reading stands meanwhile. */
    followParagraph(): void;
    /** Chooses `chosen` at the page's caret for the text typed next (EDITOR_APP "Formats at a
     * caret"), in place of what is chosen there: '' once it is, else why it cannot be written
     * there; null where the caret has gone elsewhere or its page was replaced meanwhile. */
    choose(chosen: readonly TypedFormat[]): Promise<string | null>;
    /** A named style's settings and written values at the current revision, written to the
     * slice while that revision is current; nothing until the graph is read at it. */
    style(style: string): Promise<void>;
    /** The objects written in text of the current publication, written to the slice while its
     * document, revision and publication are current; nothing when read for it already. Read when
     * wanted (`painted` omitted), and at each paint (`painted`, false when its pages paint none:
     * none, unasked) once they have been wanted. */
    textObjects(painted?: boolean): Promise<void>;
}

/** The composition reading is held while its sources are current. A refused
 * or failed one is held while the publication is the same too: asking again then would only say
 * the same, and a new publication (after Trust, or a render) is when it may say otherwise. */
function compositionReader(deps: QueriesDeps) {
    let held: (CompositionReading & { publication: string }) | null = null;
    let asking: { key: ModelKey; reading: Promise<CompositionState | null> } | null = null;
    async function read({ publication, ...sources }: ModelKey) {
        const { document, revision } = sources;
        let reading: CompositionReading;
        try {
            const result = await deps.session.queryComposition(document, revision);
            const state =
                result.status || !result.composition
                    ? null
                    : withAmounts(result.composition, deps.session.current, revision);
            const refused = !state || state.outcome ? say('composition.unread') : '';
            reading = { ...sources, state, refused };
        } catch (error) {
            reading = { ...sources, state: null, refused: shown(error) };
        }
        const now = deps.session.current;
        if (!now || !sameSources(sources, now) || deps.session.pending.length) return null;
        held = { ...reading, publication };
        deps.model.set({ composition: reading });
        return reading.state;
    }
    return (): Promise<CompositionState | null> => {
        const now = modelKey(deps.session.current);
        if (!now || deps.session.pending.length) return Promise.resolve(null);
        if (
            held &&
            sameSources(held, now) &&
            (!held.refused || held.publication === now.publication)
        )
            return Promise.resolve(held.state);
        if (!asking || !sameModel(asking.key, now)) {
            const reading = read(now).finally(() => {
                if (asking?.reading === reading) asking = null;
            });
            asking = { key: now, reading };
        }
        return asking.reading;
    };
}

// The paragraph's reader loads with the first reading wanted: the caret's paragraph followed, read
// or chosen at. None is held until then; while its code (`load`) cannot be fetched it reads
// nothing, and the next reading wanted fetches it again.
export function lazyParagraph(
    deps: ParagraphReadingDeps,
    load = () => import('./paragraph_reading'),
): ParagraphReader {
    let reader: ParagraphReader | null = null;
    const loaded = heldPart(() => loadPart(load).then((m) => (reader = m.paragraphReader(deps))));
    // What the reader does once its code is here: nothing while it cannot be fetched.
    const later = <T>(use: (r: ParagraphReader) => Promise<T>) => loaded().then(use, () => null);
    return {
        now: () => reader?.now() ?? later((r) => r.now()),
        held: () => reader?.held() ?? null,
        follow: () => (reader ? reader.follow() : void later(async (r) => r.follow())),
        choose: (chosen) => reader?.choose(chosen) ?? later((r) => r.choose(chosen)),
    };
}

// The objects in text's reader loads when they are first wanted: Layers shown, or one chosen; a
// page painted meanwhile reads them again. One whose code could not load is let go, so that the
// next wish loads it again.
function lazyTextObjects(deps: QueriesDeps): QueriesService['textObjects'] {
    let reader: Promise<(painted: boolean) => Promise<void>> | null = null;
    return (painted) => {
        if (painted !== undefined && !reader) return Promise.resolve();
        reader ??= loadPart(() => import('./text_objects_reading')).then(
            (m) => m.textObjectsReader(deps),
            (error: unknown) => {
                reader = null;
                throw error;
            },
        );
        return reader.then((read) => read(painted ?? true));
    };
}

export function createQueriesService(deps: QueriesDeps): QueriesService {
    let read: ModelState['publishing'] = null;
    const heldGraph = () =>
        read?.key.libraryGeneration === deps.session.current?.libraryGeneration ? read : null;
    const paragraph = lazyParagraph({ ...deps, graph: heldGraph });
    return {
        async publishing() {
            const before = modelKey(deps.session.current);
            const result = await deps.session.queryPublishing();
            const after = modelKey(deps.session.current);
            const graph = result.publishing;
            if (
                graph &&
                !result.status &&
                before &&
                after &&
                deps.session.pending.length === 0 &&
                sameSources(before, after)
            ) {
                const written = stylesWritten(graph, sourceBytes(deps.session.current!));
                deps.model.set({ publishing: (read = { key: after, graph, written }) });
            }
            return result;
        },
        composition: compositionReader(deps),
        paragraph: paragraph.now,
        paragraphHeld: paragraph.held,
        followParagraph: paragraph.follow,
        choose: paragraph.choose,
        style: styleReader({ ...deps, graph: heldGraph }),
        textObjects: lazyTextObjects(deps),
    };
}
