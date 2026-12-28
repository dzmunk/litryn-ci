// The typography of the text selection (the `model` slice's `paragraph`): its paragraphs'
// composition settings, where each comes from, and their paragraph style. It is read through the
// session's slot for the selection the page holds, or the source caret or range when Source has
// the keyboard (the worker maps it to the page's target), one reading per selection, revision and
// publication, and written only while all three are still current. The last reading stands until
// the next one arrives, so Properties never empties or blinks: while the person types in one
// paragraph it is read again only once typing rests, and at once when the caret moves elsewhere.
// Each field written as an expression, by the paragraph, a scope round it or a style it takes, is
// read with the value it gives, which Replace with Fixed Value writes (PUBLISHING "Shared values").
// At the page's caret it says too what the text typed next there has, with what is chosen for it
// (EDITOR_APP "Formats at a caret"); of a selection its words, and of both the link they stand in.
import { withAmounts } from './amounts_reading';
import { TYPING_REST_MS } from './typing_rest';
import {
    COMPOSITION_FIELDS,
    type CompositionState,
    type ParagraphKinds,
    type RefusedText,
    type SelectedText,
    type TypedFormat,
    type WrittenOption,
} from '../protocol';
import type { Answers } from '../replies';
import type { CaretPlace, Given, ModelKey, ModelState, ParagraphReading } from '../state/slices';
import { say, shown } from '../messages/say';
import { problemText } from './problem_names';
import type { Writer } from '../state/store';
import { expression } from '../edits/value_reads';
import { storyNamed } from '../edits/story_names';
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
    /** The page's caret and what is chosen there for the text typed next; null for any other
     * selection. */
    caret(): CaretPlace | null;
    /** The caret is read: of what is chosen there only `chosen` stays. */
    keep(chosen: readonly TypedFormat[]): void;
    /** The story the page's text selection stands in, null for Source's or none. */
    story(): string | null;
}

export interface ParagraphReadingDeps {
    session: Pick<SessionService, 'current' | 'pending' | 'queryParagraph' | 'queryGiven'>;
    page: ParagraphPage;
    model: Writer<ModelState>;
    /** The publishing graph as the `model` slice holds it, with each style's options as written. */
    graph(): ModelState['publishing'];
}

type Key = ModelKey & { target: readonly string[]; caret: CaretPlace | null };

const sameKey = (a: Key, b: Key) =>
    a.document === b.document &&
    a.revision === b.revision &&
    a.publication === b.publication &&
    a.target.length === b.target.length &&
    a.target.every((token, i) => token === b.target[i]) &&
    JSON.stringify(a.caret) === JSON.stringify(b.caret);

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
        caret: deps.page.caret(),
    };
}

/** Each field's supplier and whether it is mixed, by the field's name. */
function fieldStates(state: CompositionState): ParagraphReading['fields'] {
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

/** What a reading says that finds no paragraph. */
const NO_PARAGRAPH = {
    place: null,
    state: null,
    fields: {},
    scopes: [],
    indents: 0,
    list: null,
    kinds: { now: [], can: [], level: 0, problem: 0, named: false } as ParagraphKinds,
    link: null,
    table: null,
    counted: null,
    effective: {},
    differ: [],
    text: null,
    given: {},
};

type Text = Answers['paragraph-settings']['text'];
const isRefused = (text: Text): text is RefusedText => !!text && 'refused' in text;

/** The text the reading `key` asks is of: the words selected, or typed next at the page's caret.
 * Text typed at Source's caret is source. */
const textOf = (key: Key, text: Text): SelectedText | null =>
    !text || isRefused(text) || (text.caret && !key.caret) ? null : text;

/** Where each option written as an expression starts: the scopes', the list's, the numbered
 * element's and those of the styles the paragraph and its scopes take, with their bases. */
function expressionStarts(
    key: Key,
    result: Answers['paragraph-settings'],
    graph: ModelState['publishing'],
) {
    const starts = new Set<number>();
    const add = (options: readonly WrittenOption[] | null | undefined) => {
        for (const [, value, start] of options ?? [])
            if (value !== null && start !== undefined && expression(value)) starts.add(start);
    };
    for (const scope of result.scopes ?? []) add(scope.fields);
    add(result.list);
    add(result.counted?.own);
    add(result.counted?.style);
    const text = textOf(key, result.text);
    add(text?.given.map(([name, value, start]) => [name, value, start ?? undefined]));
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
 * which typing in one paragraph keeps; Source's, whose places name no paragraph, is one. */
const place = (target: readonly string[]) => (target.length === 10 ? target[7] : target[0]);

export interface ParagraphReader {
    /** Reads the selection's typography, or returns the reading held for it; null while there is
     * no page selection, input is unfinished, or the reading was refused or overtaken. */
    now(): Promise<CompositionState | null>;
    /** The reading held for the selection now, or null. */
    held(): ParagraphReading | null;
    /** The page's caret moved or the document changed under it: reads again at once in another
     * paragraph or with the revision unchanged, and once typing rests within the same one. */
    follow(): void;
    /** Chooses `chosen` at the page's caret for the text typed next, in place of what is chosen
     * there, by reading the caret with it: '' once it is, else why it cannot be written there, and
     * null where the caret has gone elsewhere or its page was replaced meanwhile. */
    choose(chosen: readonly TypedFormat[]): Promise<string | null>;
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

/** The story the selection stands in when the story list holds it by a name a question can
 * give, whose settings the question reads besides (the Story composer's). */
function storyOf(deps: ParagraphReadingDeps, key: Key) {
    const story = deps.page.story();
    const graph = deps.graph();
    return story !== null &&
        storyNamed(story) &&
        graph?.key.document === key.document &&
        graph.graph.stories.some((s) => s.id === story)
        ? story
        : undefined;
}

/** What the engine reads for `key`, or why it is not read, and why what is chosen at the caret
 * cannot be written there; null when it is never asked, the selection having moved on from
 * `standing` while the question waited its turn. */
async function ask(deps: ParagraphReadingDeps, key: Key, standing = key) {
    const unread = (refused: string) => ({ ...key, ...NO_PARAGRAPH, refused });
    let reading: ParagraphReading,
        barred: RefusedText | null = null;
    try {
        const result = await deps.session.queryParagraph({
            ...key,
            story: storyOf(deps, key),
            fresh: () => current(deps, standing),
        });
        if (!result) return null;
        if (isRefused(result.text)) barred = result.text;
        const source = key.target[0] === 'source';
        if (result.status || !result.composition)
            // A source caret has none when it is not in a paragraph's text the page shows.
            reading = unread(say(source ? 'paragraph.source-caret' : 'paragraph.unread'));
        else {
            const state = withAmounts(result.composition, deps.session.current, key.revision);
            reading = {
                ...key,
                place: source ? (result.reveal ?? null) : key.target,
                state,
                fields: fieldStates(state),
                scopes: result.scopes ?? [],
                indents: result.indents ?? 0,
                list: result.list ?? null,
                kinds: result.kinds ?? NO_PARAGRAPH.kinds,
                link: result.link ?? null,
                table: result.table ?? null,
                counted: result.counted ?? null,
                effective: result.effective ?? {},
                differ: result.differ ?? [],
                text: textOf(key, result.text),
                boxPainted: result.boxPainted,
                given: await givenValues(deps, key, expressionStarts(key, result, deps.graph())),
                refused: '',
            };
        }
    } catch (error) {
        reading = unread(shown(error));
    }
    return { reading, barred };
}

/** Holds a reading and shows it. What is chosen at the caret but changes nothing there is chosen no
 * longer. */
function install(deps: ParagraphReadingDeps, held: Held, reading: ParagraphReading) {
    const { caret, text } = reading;
    const chosen = caret?.chosen.filter((_, i) => !text?.idle?.includes(i)) ?? [];
    held.reading = caret ? { ...reading, caret: { ...caret, chosen } } : reading;
    if (caret) deps.page.keep(chosen);
    deps.model.set({ paragraph: held.reading });
}

async function read(
    deps: ParagraphReadingDeps,
    held: Held,
    key: Key,
): Promise<CompositionState | null> {
    const answer = await ask(deps, key);
    if (!answer || !current(deps, key)) return null;
    const { reading, barred } = answer;
    if (barred && key.caret?.chosen.length) {
        // What was chosen cannot be written where the caret has come to: it is dropped.
        deps.page.keep([]);
        return readNow(deps, held);
    }
    install(deps, held, reading);
    return reading.state;
}

/** Why what is chosen cannot be written at the caret, in plain words. */
function refusedText({ refused, problem }: RefusedText) {
    if (problem) return problemText(problem);
    if (refused === 10) return say('format.refused-typed.10');
    if (refused === 12) return say('format.refused.12');
    return say(refused === 11 ? 'format.refused-typed.11' : 'format.refused-typed');
}

async function choose(
    deps: ParagraphReadingDeps,
    held: Held,
    chosen: readonly TypedFormat[],
): Promise<string | null> {
    const key = keyNow(deps);
    if (!key?.caret) return null;
    const answer = await ask(deps, { ...key, caret: { ...key.caret, chosen } }, key);
    if (!answer || !current(deps, key)) return null;
    const { reading, barred } = answer;
    if (barred) return refusedText(barred);
    if (reading.refused) return reading.refused;
    install(deps, held, reading);
    return '';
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
        held() {
            const key = keyNow(deps);
            return key && held.reading && sameKey(held.reading, key) ? held.reading : null;
        },
        follow: () => follow(deps, held, rest),
        choose: (chosen) => choose(deps, held, chosen),
    };
}
