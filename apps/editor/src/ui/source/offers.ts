// What can be written at a place in Source, as the language service answers it (EDITOR_APP "Source
// completion"), and which of it fits the word typed there. The service alone knows the language:
// this reads its answer and compares letters.

/** One thing to write: its name, what it is in a word, what it does, what else there is to know of
 * it (`said`), and what stands in place of the word at the caret once it is taken. */
export interface Offer {
    readonly label: string;
    readonly aside: string;
    readonly means: string;
    readonly says: string;
    readonly text: string;
}

/** What can be written in place of the word from `from` to `to`. */
export interface Offers {
    readonly from: number;
    readonly to: number;
    readonly offers: readonly Offer[];
}

/** A place in Source is one of its characters, on line 0 (app/language_service.h). */
interface Range {
    readonly start: { readonly character: number };
    readonly end: { readonly character: number };
}
interface Item {
    readonly label: string;
    readonly labelDetails?: { readonly description?: string };
    readonly detail?: string;
    readonly documentation?: { readonly value: string };
    readonly textEdit: { readonly range: Range; readonly newText: string };
}

/** The answer to `textDocument/completion`, null where nothing can be written. */
export function offersIn(answer: unknown): Offers | null {
    const { items } = (answer ?? { items: [] }) as { items: readonly Item[] },
        [first] = items;
    if (!first) return null;
    // Each replaces the same word.
    const { start, end } = first.textEdit.range;
    return {
        from: start.character,
        to: end.character,
        offers: items.map((item) => ({
            label: item.label,
            aside: item.labelDetails?.description ?? '',
            means: item.detail ?? '',
            says: item.documentation?.value ?? '',
            text: item.textEdit.newText,
        })),
    };
}

/** Where `word` stands in a name, -1 where it does not; a command's backslash is part of its name
 * once it is typed. */
function found(label: string, word: string) {
    const name = word.startsWith('\\') ? label : label.replace(/^\\/, '');
    return name.toLowerCase().indexOf(word.toLowerCase());
}

/** What fits the word typed so far: the names that begin with it, then those that hold it, each in
 * the order given. */
export const fitting = (offers: readonly Offer[], word: string): readonly Offer[] => [
    ...offers.filter(({ label }) => found(label, word) === 0),
    ...offers.filter(({ label }) => found(label, word) > 0),
];

/** The answer to `textDocument/hover`: what the name from `from` to `to` is, null for no name. */
export function noteIn(answer: unknown) {
    const { contents, range } = (answer ?? {}) as { contents?: { value: string }; range: Range };
    return contents
        ? { from: range.start.character, to: range.end.character, says: contents.value }
        : null;
}
