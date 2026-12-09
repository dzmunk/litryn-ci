// Pictures written in the text: a figure around an image or an artwork, and an artwork's use, a
// drawn shape or an image in its line. Each helper returns the changes for one CodeMirror
// transaction on the native source queue, as the other source helpers do (vocabulary_source.ts).
// Explicit extension: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
import { checkRange, label, lineBounds } from './vocabulary_source.ts';

/** A story-owned figure on its own line, following the text around it. */
export function figureChanges(
    source: string,
    from: number,
    to: number,
    file: string,
    figure: string,
) {
    checkRange(source, from, to);
    if (!imageFile(file)) throw refusal('text.figure-needs-image');
    if (!label.test(figure)) throw refusal('edits.figure-id');
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    const body =
        `\\figure(${figure}){\\group(width: 3in, height: 2in, fit: contain, alt: ""){\\image("${file}")}` +
        `\\caption{Caption}}`;
    if (text.trim() === '') return [{ from: start, to: end, insert: body }];
    return [{ from: end, to: end, insert: `\n\n${body}\n` }];
}

/** A story-owned figure showing a declared artwork, its use written directly as the picture at
 * its natural size (LANGUAGE §8), with its alternative text and a caption below it. */
export function artworkFigureChanges(
    source: string,
    from: number,
    to: number,
    artwork: string,
    figure: string,
) {
    checkRange(source, from, to);
    if (!label.test(artwork)) throw refusal('text.no-artwork');
    if (!label.test(figure)) throw refusal('edits.figure-id');
    const { start, end } = lineBounds(source, from, to);
    const text = source.slice(start, end);
    const body = `\\figure(${figure}){\\${artwork}(alt: "")\n\\caption{Caption}}`;
    if (text.trim() === '') return [{ from: start, to: end, insert: body }];
    return [{ from: end, to: end, insert: `\n\n${body}\n` }];
}

/** The artworks this source declares, first written first, for a figure's picture. */
export function artworkNames(source: string) {
    const names = [...source.matchAll(/\\artwork\(\s*([A-Za-z][A-Za-z0-9_-]*)\s*[,)]/g)].map(
        (match) => match[1],
    );
    return [...new Set(names)].filter((name) => label.test(name));
}

/** A declared artwork's use in its line at the caret, at its natural size (LANGUAGE §5): `{}`
 * ends its name when what follows would continue it or open its options or body, as the editor
 * ends one that text is typed after. */
export function inlineArtworkChanges(source: string, from: number, to: number, artwork: string) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    if (!label.test(artwork)) throw refusal('text.no-artwork');
    const ended = /[A-Za-z0-9_.({[-]/.test(source.charAt(to)) ? '{}' : '';
    return [{ from, to, insert: `\\${artwork}${ended}` }];
}

/** A drawn shape in its line at the caret (LANGUAGE §5), drawn as an artwork holding it alone
 * would be, at its natural size: a small black square, which Source edits to any shape, size,
 * paint or anchor. */
export function inlineShapeChanges(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    return [{ from, to, insert: '\\rectangle(width: 3mm, height: 3mm, fill: black)' }];
}

/** An image in its line at the caret, at its file's natural size (LANGUAGE §5): a large letter
 * of the text, which `width:` or `height:` written in Source scales in proportion. */
export function inlineImageChanges(source: string, from: number, to: number, file: string) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    if (!imageFile(file)) throw refusal('text.inline-needs-image');
    return [{ from, to, insert: `\\image("${file}")` }];
}

// A project path an image may name, as litryn_resource_path_valid admits it: `/`-separated
// segments of letters, digits, `.`, `_` and `-`, none `.` or `..`, ending in .png, .jpg, .jpeg,
// .tif, .tiff, .pdf or .svg.
function imageFile(path: string) {
    return (
        path.length > 4 &&
        path.length < 256 &&
        /\.(?:png|jpe?g|tiff?|pdf|svg)$/.test(path) &&
        path
            .split('/')
            .every(
                (segment) =>
                    /^[A-Za-z0-9._-]+$/.test(segment) && segment !== '.' && segment !== '..',
            )
    );
}

/** The files this source's images name, first written first, for choosing a figure's picture. */
export function imageFiles(source: string) {
    const files = [...source.matchAll(/\\image\(\s*"([^"\\]*)"/g)].map((match) => match[1]);
    return [...new Set(files)].filter(imageFile);
}
