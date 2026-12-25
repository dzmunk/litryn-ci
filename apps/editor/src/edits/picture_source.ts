// Pictures written in the text: a figure around an image or an artwork, and an artwork's use, a
// drawn shape or an image in its line. Each helper returns the changes for one CodeMirror
// transaction on the native source queue, as the other source helpers do (vocabulary_source.ts).
// Explicit extension: the tests load this module in Node directly.
import { refusal } from '../messages/say.ts';
import { atomSource, checkRange, label, lineBounds } from './vocabulary_source.ts';

/** A figure belongs to the text even when the caret stands just before the closing
 * brace of a one-line body. Never replace the surrounding command. Its picture and its caption
 * stand on lines of their own two spaces deeper, each line ended as the file ends its lines. */
function placeFigure(source: string, from: number, to: number, figure: string, picture: string) {
    if (!label.test(figure)) throw refusal('edits.figure-id');
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const { start, end } = lineBounds(source, from, to);
    const body = [`\\figure(${figure}){`, picture, '\\caption{Caption}']
        .filter(Boolean)
        .join(`${eol}  `)
        .concat(`${eol}}`);
    if (!source.slice(start, end).trim()) return [{ from: start, to: end, insert: body }];
    if (/^[ \t]*}/.test(source.slice(to, end))) {
        const before = source.slice(start, to).trimEnd();
        const gap = !before ? '' : before.endsWith('{') ? eol : eol + eol;
        return [{ from: to, to, insert: gap + body + eol }];
    }
    return [{ from: end, to: end, insert: eol + eol + body + eol }];
}

/** A figure without an image starts with a caption the person can edit on the page. */
export function figureChanges(
    source: string,
    from: number,
    to: number,
    file: string | null,
    figure: string,
) {
    checkRange(source, from, to);
    if (file !== null && !imageFile(file)) throw refusal('text.figure-image-path');
    const picture =
        file === null
            ? ''
            : `\\group(width: 3in, height: 2in, fit: contain, alt: ""){\\image("${file}")}`;
    return placeFigure(source, from, to, figure, picture);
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
    return placeFigure(source, from, to, figure, `\\${artwork}(alt: "")`);
}

/** The artworks this source declares, first written first, for a figure's picture. */
export function artworkNames(source: string) {
    const names = [...source.matchAll(/\\artwork\(\s*([A-Za-z][A-Za-z0-9_-]*)\s*[,)]/g)].map(
        (match) => match[1],
    );
    return [...new Set(names)].filter((name) => label.test(name));
}

/** A declared artwork's use in its line at the caret, at its natural size (LANGUAGE §5), its name
 * ended as every atom the editor writes (atomSource). */
export function inlineArtworkChanges(source: string, from: number, to: number, artwork: string) {
    checkRange(source, from, to);
    if (from !== to) throw refusal('edits.no-selection');
    if (!label.test(artwork)) throw refusal('text.no-artwork');
    return [{ from, to, insert: atomSource(artwork, source, to) }];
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
