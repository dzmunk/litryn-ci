// How the editor names styles: a `for:` style with no name of its own has the id `#N`.
import type { PublishingState } from './protocol';

/** Whether a style id is the `#N` of a `for:` style with no name of its own. */
export const unnamedStyle = (id: string) => /(^|\.)#\d+$/.test(id);

/** `for \heading(level: 2)`, written as source writes the selector. */
export function selectorText(selector: NonNullable<PublishingState['styles'][number]['for']>) {
    const options = [
        selector.kind ? `kind: ${selector.kind}` : '',
        selector.level ? `level: ${selector.level}` : '',
    ].filter(Boolean);
    return `\\${selector.command}${options.length ? `(${options.join(', ')})` : ''}`;
}

/** A style as the Styles dialog lists it: its name, then what it styles by default. */
export function styleLabel(named: PublishingState['styles'][number]) {
    if (!named.for) return named.id;
    const target = `for ${selectorText(named.for)}`;
    return unnamedStyle(named.id) ? target : `${named.id} (${target})`;
}
