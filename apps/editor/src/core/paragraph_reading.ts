// The typography of the text selection (the `model` slice's `paragraph`): its paragraphs'
// composition settings, where each comes from, and their paragraph style. It is read through the
// session's slot for the selection the page holds, or the source caret or range when Source has
// the keyboard (the worker maps it to the page's target), one reading per selection, revision and
// publication, and written only while all three are still current. The last reading stands until
// the next one arrives, so Properties never empties or blinks: while the person types in one
// paragraph it is read again only once typing rests, and at once when the caret moves elsewhere.
// Each field written as an expression, by the paragraph, a scope round it or a style it takes, is
// read with the value it gives, which Replace with Fixed Value writes (PUBLISHING "Shared values").
import { withAmounts } from './amounts_reading';
import { TYPING_REST_MS } from './typing_rest';
import {
    COMPOSITION_FIELDS,
    type CompositionState,
    type Snapshot,
    type WrittenOption,
} from '../protocol';
import type { Given, ModelKey, ModelState, ParagraphReading } from '../state/slices';
import { say, shown } from '../messages/say';
import type { Writer } from '../state/store';
import { expression } from '../edits/value_reads';
import type { SessionService } from './session';

/** The page's side of the reading. */
export interface ParagraphPage {
    /** The page's text selection as owner tokens, `['source', from, to]` for Source's, or null
     * without one on the current publication. */
    target(): readonly string[] | null;
    /** No composition, page input or typing still waiting for its caret is unfinished. */
    idle(): boolean;
    /** When the last key typed on the page was sent (performance.now()), 0 before any. */
    typedAt(): number;
}

interface ParagraphReadingDeps {
    session: Pick<SessionService, 'current' | 'pending' | 'queryParagraph' | 'queryGiven'>;
    page: ParagraphPage;
    model: Writer<ModelState>;
    /** The publishing graph as the `model` slice holds it, with each style's options as written. */
    graph(): ModelState['publishing'];
}

type Key = ModelKey & { target: readonly string[] };

const sameKey = (a: Key, b: Key) =>
    a.document === b.document &&
    a.revision === b.revision &&
    a.publication === b.publication &&
    a.target.length === b.target.length &&
    a.target.every((token, i) => token === b.target[i]);

/** The selection, revision and publication now, or null without a page selection. */
function keyNow(deps: ParagraphReadingDeps): Key | null {
    const current = deps.session.current;
    const target = deps.page.target();
    if (!current || !target) return null;
    return {
        document: current.document,
        revision: current.revision,
        publication: current.artifact?.publication ?? '',
        target: [...target],
    };
}

/** Each field's supplier and whether it is mixed, by the field's name. */
function fieldStates(state: CompositionState | null): ParagraphReading['fields'] {
    if (!state) return {};
    return Object.fromEntries(
        COMPOSITION_FIELDS.map((name, i) => [
            name,
            {
                supplier: state.scopes[i] ?? 0,
                mixed: !!(state.mixed & (1 << i)),
                mixedSupplier: !!(state.scopeMixed & (1 << i)),
            },
        ]),
    );
}

/** Where each option written as an expression starts: the scopes', the list's, the numbered
 * element's and those of the styles the paragraph and its scopes take, with their bases. */
function expressionStarts(key: Key, result: Snapshot, graph: ModelState['publishing']) {
    const starts = new Set<number>();
    const add = (options: readonly WrittenOption[] | null | undefined) => {
        for (const [, value, start] of options ?? [])
            if (value !== null && start !== undefined && expression(value)) starts.add(start);
    };
    for (const scope of result.scopes ?? []) add(scope.fields);
    add(result.list);
    add(result.counted?.own);
    add(result.counted?.style);
    const styles = graph?.key.document === key.document ? graph.graph.styles : [];
    const named = new Set((result.scopes ?? []).map((scope) => scope.style));
    const index = result.composition?.style ?? 0;
    if (index > 0 && styles[index - 1]) named.add(styles[index - 1]!.id);
    for (const name of named) {
        let at = styles.findIndex((s) => s.id === name);
        for (let depth = 0; at >= 0 && depth < 16; ++depth) {
            const style = styles[at]!;
            const written = graph!.written?.[style.id] ?? {};
            add(
                Object.entries(style.written ?? {}).map(
                    ([option, { start }]) => [option, written[option] ?? null, start] as const,
                ),
            );
            at = style.base ?? -1;
        }
    }
    return [...starts].sort((a, b) => a - b).slice(0, 256);
}

/** The value each start's expression gives; none where the query is refused. */
async function givenValues(deps: ParagraphReadingDeps, key: Key, starts: readonly number[]) {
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

/** The native target in a page selection's tokens (`commandSelection`: the target is the eighth),
 * which typing in one paragraph keeps. */
const place = (target: readonly string[]) => (target.length === 10 ? target[7] : null);

interface ParagraphReader {
    /** Reads the selection's typography, or returns the reading held for it; null while there is
     * no page selection, input is unfinished, or the reading was refused or overtaken. */
    now(): Promise<CompositionState | null>;
    /** The page's target of the reading held for the selection now, or null. */
    place(): readonly string[] | null;
    /** The page's caret moved or the document changed under it: reads again at once in another
     * paragraph or with the revision unchanged, and once typing rests within the same one. */
    follow(): void;
}

interface Held {
    reading: ParagraphReading | null;
    asking: { key: Key; reading: Promise<CompositionState | null> } | null;
    resting: ReturnType<typeof setTimeout> | null;
}

/** Whether `key` is still the selection, revision and publication, with nothing pending. */
function current(deps: ParagraphReadingDeps, key: Key) {
    const now = keyNow(deps);
    return !!now && sameKey(now, key) && deps.session.pending.length === 0;
}

async function read(deps: ParagraphReadingDeps, held: Held, key: Key) {
    let reading: ParagraphReading;
    try {
        const result = await deps.session.queryParagraph(key.document, key.revision, [
            ...key.target,
        ]);
        const state =
            result.status || !result.composition
                ? null
                : withAmounts(result.composition, deps.session.current, key.revision);
        const source = key.target[0] === 'source';
        const given = state
            ? await givenValues(deps, key, expressionStarts(key, result, deps.graph()))
            : {};
        reading = {
            ...key,
            place: !state ? null : source ? (result.reveal ?? null) : key.target,
            state,
            fields: fieldStates(state),
            scopes: state ? (result.scopes ?? []) : [],
            list: state ? (result.list ?? null) : null,
            counted: state ? (result.counted ?? null) : null,
            effective: (state && result.effective) || {},
            boxPainted: state ? result.boxPainted : undefined,
            given,
            // A source caret has none when it is not in a paragraph's text the page shows.
            refused: state ? '' : say(source ? 'paragraph.source-caret' : 'paragraph.unread'),
        };
    } catch (error) {
        reading = {
            ...key,
            place: null,
            state: null,
            fields: {},
            scopes: [],
            list: null,
            counted: null,
            effective: {},
            given: {},
            refused: shown(error),
        };
    }
    if (!current(deps, key)) return null;
    held.reading = reading;
    deps.model.set({ paragraph: reading });
    return reading.state;
}

function readNow(deps: ParagraphReadingDeps, held: Held): Promise<CompositionState | null> {
    const key = keyNow(deps);
    if (!key || deps.session.pending.length || !deps.page.idle()) return Promise.resolve(null);
    if (held.reading && sameKey(held.reading, key)) return Promise.resolve(held.reading.state);
    if (!held.asking || !sameKey(held.asking.key, key)) {
        const reading = read(deps, held, key).finally(() => {
            if (held.asking?.reading === reading) held.asking = null;
        });
        held.asking = { key, reading };
    }
    return held.asking.reading;
}

function follow(deps: ParagraphReadingDeps, held: Held, rest: number) {
    if (held.resting) clearTimeout(held.resting);
    held.resting = null;
    const key = keyNow(deps),
        last = held.reading;
    if (!key) return;
    // Typing: a key sent within the rest, the caret still in the paragraph last read. Another
    // edit (a Properties field, Undo) is read at once.
    const typing =
        !!last &&
        last.document === key.document &&
        last.revision !== key.revision &&
        performance.now() - deps.page.typedAt() < rest &&
        place(last.target) !== null &&
        place(last.target) === place(key.target);
    if (!typing) {
        void readNow(deps, held);
        return;
    }
    // Read when typing rests: the editor's one rest (core/typing_rest.ts), from its last key.
    held.resting = setTimeout(
        () => {
            held.resting = null;
            void readNow(deps, held);
        },
        Math.max(0, deps.page.typedAt() + rest - performance.now()),
    );
}

export function paragraphReader(
    deps: ParagraphReadingDeps,
    rest = TYPING_REST_MS,
): ParagraphReader {
    const held: Held = { reading: null, asking: null, resting: null };
    return {
        now: () => readNow(deps, held),
        place() {
            const key = keyNow(deps);
            return key && held.reading && sameKey(held.reading, key) ? held.reading.place : null;
        },
        follow: () => follow(deps, held, rest),
    };
}
