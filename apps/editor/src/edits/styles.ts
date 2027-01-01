// How the editor names styles: a `for:` style with no name of its own has the id `#N`, and the
// document's style, `\document`'s own options (LANGUAGE §6), the id `#document`.
import type { PublishingState } from '../protocol';

/** The id of the document's style, which no source spells. */
export const DOCUMENT_STYLE = '#document';

/** Whether a style can be named, by a paragraph, a story or another style: neither the document's
 * style nor a `for:` style with no name of its own. */
export const nameableStyle = (id: string) => id !== DOCUMENT_STYLE && !unnamedStyle(id);

/** Whether a style id is the `#N` of a `for:` style with no name of its own. */
export const unnamedStyle = (id: string) => /(^|\.)#\d+$/.test(id);

/** The library qualifier of a library's style (`house` of `house.body`), or '' for the document's. */
export const libraryOf = (id: string) => /^([^.#]+)\./.exec(id)?.[1] ?? '';

/** `for \heading(level: 2)`, written as source writes the selector. */
function selectorText(selector: NonNullable<PublishingState['styles'][number]['for']>) {
    const options = [
        selector.kind ? `kind: ${selector.kind}` : '',
        selector.level ? `level: ${selector.level}` : '',
    ].filter(Boolean);
    return `\\${selector.command}${options.length ? `(${options.join(', ')})` : ''}`;
}

/** Where a value that style `id` gives comes from, as a field's mark says it: the document, or the
 * style by its name, else by what it styles, as `styles` have it. */
export function fromStyle(id: string, styles: PublishingState['styles'] = []) {
    const target = unnamedStyle(id) && styles.find((s) => s.id === id)?.for;
    const named = target ? `the style for ${selectorText(target)}` : `the style ${id}`;
    const source = id === DOCUMENT_STYLE ? 'the document' : named;
    return { origin: 'inherited' as const, source, style: id };
}

/** A style as the Styles dock and Edit Style list it: its name, then what it styles by default. */
export function styleLabel(named: PublishingState['styles'][number]) {
    if (named.id === DOCUMENT_STYLE) return 'Document';
    if (!named.for) return named.id;
    const target = `for ${selectorText(named.for)}`;
    return unnamedStyle(named.id) ? target : `${named.id} (${target})`;
}
