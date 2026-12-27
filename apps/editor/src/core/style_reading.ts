// A named style as the Edit Style dialog shows it (the `model` slice's `style`): its composition
// settings with where each comes from, read through the session's slot, and the value of each
// option it and its bases write as written, taken from the source at the revision the publishing
// graph was read under, with the value each one written as an expression gives. One reading per
// style and revision, written only while both are current.
import { withAmounts } from './amounts_reading';
import { COMPOSITION_FIELDS, type CompositionState, type PublishingState } from '../protocol';
import type { Given, ModelKey, ModelState, StyleReading } from '../state/slices';
import { say, shown } from '../messages/say';
import type { Writer } from '../state/store';
import type { SessionService } from './session';
import { base64Bytes } from '../edits/base64';
import { expression } from '../edits/value_reads';

interface StyleReadingDeps {
    session: Pick<
        SessionService,
        'current' | 'pending' | 'queryStyle' | 'queryLibraries' | 'queryGiven'
    >;
    /** The publishing graph as the `model` slice holds it. */
    graph(): { key: ModelKey; graph: PublishingState } | null;
    model: Writer<ModelState>;
}

const decoder = new TextDecoder();

/** Each option a style writes, as written: its value's bytes in the source. */
function writtenValues(
    style: PublishingState['styles'][number],
    source: Uint8Array,
): Record<string, string> {
    return Object.fromEntries(
        Object.entries(style.written).map(([name, { start, length }]) => [
            name,
            decoder.decode(source.subarray(start, start + length)),
        ]),
    );
}

const sourceBytes = base64Bytes;

/** Each style's own options as written, by style, from the source (base64) the graph was read
 * under. */
export function stylesWritten(graph: PublishingState, source: string) {
    const bytes = sourceBytes(source);
    return Object.fromEntries(graph.styles.map((s) => [s.id, writtenValues(s, bytes)]));
}

/** Each composition field's supplier, numbered as the wire numbers suppliers, and whether the
 * style itself writes it. */
function fieldStates(state: CompositionState | null): StyleReading['fields'] {
    if (!state) return {};
    return Object.fromEntries(
        COMPOSITION_FIELDS.map((name, i) => [
            name,
            { supplier: state.scopes[i] ?? 0, own: !!(state.specified & (1 << i)) },
        ]),
    );
}

/** The options the style and each of its bases write, by style, nearest first, and where each
 * starts. */
function chainValues(graph: PublishingState, style: string, source: string) {
    const bytes = sourceBytes(source);
    const written: Record<string, Record<string, string>> = {};
    const starts: Record<string, Record<string, number>> = {};
    let at: number | null = graph.styles.findIndex((s) => s.id === style);
    for (let depth = 0; at !== null && at >= 0 && depth < 16; ++depth) {
        const declared: PublishingState['styles'][number] = graph.styles[at]!;
        written[declared.id] = writtenValues(declared, bytes);
        starts[declared.id] = Object.fromEntries(
            Object.entries(declared.written).map(([name, { start }]) => [name, start]),
        );
        at = declared.base;
    }
    return { written, starts };
}

/** The value each option written as an expression gives, by where it starts; none where the
 * query is refused. */
async function givenValues(
    deps: StyleReadingDeps,
    key: { document: string; revision: string },
    chain: ReturnType<typeof chainValues>,
) {
    const starts = Object.entries(chain.written)
        .flatMap(([style, options]) =>
            Object.entries(options)
                .filter(([, text]) => expression(text))
                .map(([name]) => chain.starts[style]![name]!),
        )
        .sort((a, b) => a - b)
        .slice(0, 256);
    if (!starts.length) return {};
    try {
        const result = await deps.session.queryGiven(key.document, key.revision, starts);
        const given: Record<number, Given> = {};
        result.given?.forEach((entry, i) => {
            if (entry) given[starts[i]!] = { value: entry[0], from: entry[1], to: entry[2] };
        });
        return given;
    } catch {
        return {};
    }
}

/** The faces the Maths font field lists: the release's maths face, when the host supplies it,
 * and the families the document declares in files with an OpenType MATH table; null when the
 * project's files cannot be read at this revision, so the next reading asks again. */
async function mathsFamilies(session: Pick<SessionService, 'queryLibraries'>) {
    try {
        const state = JSON.parse(await session.queryLibraries()) as {
            releaseMaths?: string;
            assets?: { maths?: string[] }[];
        };
        const declared = (state.assets ?? []).flatMap((a) => a.maths ?? []);
        return [...new Set(state.releaseMaths ? [state.releaseMaths, ...declared] : declared)];
    } catch {
        return null;
    }
}

/** The maths faces for a document's declared faces (`key`: the document, a newline, the faces),
 * asked once per key; `found` hears of them when they arrive after a reading went out. */
function mathsReader(
    session: Pick<SessionService, 'queryLibraries'>,
    found: (document: string, families: readonly string[]) => void,
) {
    let maths: { key: string; families: readonly string[] } | null = null;
    let asking = '';
    return (key: string): readonly string[] => {
        if (!key) return [];
        if (maths?.key !== key && asking !== key) {
            asking = key;
            void mathsFamilies(session).then((families) => {
                if (asking === key) asking = '';
                if (!families) return;
                maths = { key, families };
                found(key.slice(0, key.indexOf('\n')), families);
            });
        }
        return maths?.key === key ? maths.families : [];
    };
}

type Now = { current: NonNullable<SessionService['current']>; graph: PublishingState } | null;

/** One reading of a style at a revision; a failed query is the reading's refusal. */
async function readStyle(
    deps: StyleReadingDeps,
    at: Now,
    key: { style: string; document: string; revision: string; source: string },
    mathsFor: (faces: string) => readonly string[],
): Promise<StyleReading> {
    const { style, document, revision, source } = key;
    try {
        const result = await deps.session.queryStyle(document, revision, style);
        const state =
            result.status || !result.composition
                ? null
                : withAmounts(result.composition, { revision, source }, revision);
        const faces = at ? `${document}\n${JSON.stringify(at.graph.fonts)}` : '';
        const chain = at ? chainValues(at.graph, style, source) : { written: {}, starts: {} };
        return {
            document,
            revision,
            style,
            state,
            fields: fieldStates(state),
            ...chain,
            given: state ? await givenValues(deps, key, chain) : {},
            maths: mathsFor(faces),
            refused: state ? '' : say('styles.unread'),
        };
    } catch (error) {
        const empty = { state: null, fields: {}, written: {}, starts: {}, given: {}, maths: [] };
        return { document, revision, style, ...empty, refused: shown(error) };
    }
}

/** Reads the style's settings, or keeps the reading held for it at this revision; nothing while
 * input is unfinished or the graph is not yet read at this revision. The maths faces are read
 * beside it, again only when the document's declared faces change, and never delay it. */
export function styleReader(deps: StyleReadingDeps) {
    let held: StyleReading | null = null;
    let asking = '';
    const mathsFor = mathsReader(deps.session, (document, families) => {
        if (held?.document !== document) return;
        held = { ...held, maths: families };
        deps.model.set({ style: held });
    });
    const now = (): Now => {
        const current = deps.session.current;
        const read = deps.graph();
        if (!current || deps.session.pending.length || !read) return null;
        if (read.key.document !== current.document || read.key.revision !== current.revision)
            return null;
        return { current, graph: read.graph };
    };
    async function read(
        name: string,
        key: { style: string; document: string; revision: string; source: string },
    ) {
        const reading = await readStyle(deps, now(), key, mathsFor);
        // One style's reading can take longer than that of another asked for after it, which is
        // the one shown.
        if (asking !== name) return;
        const after = now()?.current;
        if (after?.document !== key.document || after.revision !== key.revision) return;
        held = reading;
        deps.model.set({ style: reading });
    }
    return (style: string): Promise<void> => {
        const at = now();
        if (!at || !style) return Promise.resolve();
        const { document, revision, source } = at.current;
        const key = `${document}:${revision}:${style}`;
        if (held && `${held.document}:${held.revision}:${held.style}` === key)
            return Promise.resolve();
        if (asking === key) return Promise.resolve();
        asking = key;
        return read(key, { style, document, revision, source }).finally(() => {
            if (asking === key) asking = '';
        });
    };
}
