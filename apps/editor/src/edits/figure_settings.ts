// A figure's settings as the Outline's form shows and writes them: each field's text, with what
// stands where the figure or its picture writes none, and the options changed, as written.
import { quoted, unquoted } from './string_literal';

type FigureSetting = 'width' | 'height' | 'alt' | 'anchor' | 'align' | 'span';
type FigureFields<T> = Record<FigureSetting, T>;
/** The options the figure, or its picture, writes, as written. */
export type FigureWritten = Partial<FigureFields<string>>;

/** Its alternative text: a string's words, any other value as written. */
export const altText = (written = '') => unquoted(written) ?? written;

export const figureShown = (written: FigureWritten): FigureFields<string> => ({
    width: written.width ?? '',
    height: written.height ?? '',
    alt: altText(written.alt),
    anchor: written.anchor ?? 'above',
    align: written.align ?? 'center',
    span: written.span ?? '',
});

/** The options the fields change, holding `typed`; an empty value takes one out. */
export function figureChanges(written: FigureWritten, typed: FigureFields<string>) {
    const shown = figureShown(written);
    return (Object.keys(shown) as FigureSetting[])
        .filter((field) => typed[field] !== shown[field])
        .map((field) => ({
            field,
            value: field === 'alt' && typed.alt ? quoted(typed.alt) : typed[field],
        }));
}
