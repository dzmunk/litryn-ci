// What a problem is about as a person knows it, read from the source: the object whose command it
// stands in, by its kind and its own name ("Text frame photo", "Image river.png"), and the source
// in error, cut short. A command that makes nothing the panels name (a text format, a name no
// command has) is called as it is written.
import type { Problem } from '../protocol';
import { groupEnd } from './source_group';

/** What a command makes, as the editor's panels call it. */
const KINDS: Readonly<Record<string, string>> = {
    document: 'Document settings',
    paginate: 'Text flow',
    page: 'Page',
    spread: 'Spread',
    story: 'Story',
    frame: 'Text frame',
    image: 'Image',
    rectangle: 'Rectangle',
    ellipse: 'Ellipse',
    line: 'Line',
    path: 'Path',
    group: 'Group',
    artwork: 'Artwork',
    style: 'Style',
    let: 'Shared value',
    font: 'Font',
    use: 'Library',
    include: 'Included file',
    command: 'Command',
    heading: 'Heading',
    quote: 'Quote',
    list: 'List',
    item: 'Item',
    figure: 'Figure',
    caption: 'Caption',
    table: 'Table',
    row: 'Row',
    cell: 'Cell',
    contents: 'Contents',
    equation: 'Equation',
    footnote: 'Footnote',
    endnote: 'Endnote',
    ref: 'Reference',
    link: 'Link',
};
/** Those with no name of their own, told by how their text begins. */
const BY_TEXT = new Set(['heading', 'quote', 'item', 'caption', 'cell', 'footnote', 'endnote']);

const NAME = String.raw`(?:"([^"\\\n]*)"|([A-Za-z][A-Za-z0-9.-]*)(?=\s*[,)]))`;
/** The name written first in a command's options, and one written by its own option. */
const FIRST = new RegExp(String.raw`^\(\s*${NAME}`);
const OWN = new RegExp(String.raw`[(,]\s*(?:id|name|target|file|family|library)\s*:\s*${NAME}`);

/** `text` on one line, cut after `most` characters. */
function cut(text: string, most: number) {
    const line = text.replace(/\s+/g, ' ').trim();
    return line.length > most ? `${line.slice(0, most - 1).trimEnd()}…` : line;
}

/** The name a command's `options` give it: a file by its last part. */
function named(command: string, options: string) {
    // A shared value's name is its option's: `\let(rust: …)`; a style for elements, whose they are.
    if (command === 'let') return /^\(\s*([A-Za-z][A-Za-z0-9.-]*)\s*:/.exec(options)?.[1] ?? '';
    const elements =
        command === 'style' && /^\(\s*for\s*:\s*(\\[a-z-]+(?:\([^)]*\))?)/.exec(options)?.[1];
    if (elements) return `for ${cut(elements, 40)}`;
    const found = FIRST.exec(options) ?? OWN.exec(options);
    const name = found?.[1] ?? found?.[2] ?? '';
    return command === 'link' ? cut(name, 40) : name.slice(name.lastIndexOf('/') + 1);
}

/** The words the body opening at `at` begins with, without its commands; '' without a body. */
function opening(text: string, at: number) {
    if (text[at] !== '{') return '';
    const end = groupEnd(text, at) - 1;
    const body = text.slice(at + 1, Math.min(end > at ? end : text.length, at + 400));
    return cut(body.replace(/\\[A-Za-z][A-Za-z0-9.-]*(?:\([^)]*\))?|[{}]/g, ''), 32);
}

/** The object whose command begins at `at`, and its command's name; plain text for none. */
export function problemObject(text: string, at: number | undefined) {
    if (at === undefined) return { command: '', object: 'Text' };
    const command = /^\\([A-Za-z][A-Za-z0-9.-]*)/.exec(text.slice(at, at + 100))?.[1] ?? '';
    const kind = Object.hasOwn(KINDS, command) ? KINDS[command]! : '';
    if (!kind) return { command, object: cut(`\\${command}`, 40) };
    let body = at + 1 + command.length,
        options = '';
    if (text[body] === '(') {
        const end = groupEnd(text, body);
        options = text.slice(body, end < 0 ? body + 400 : end);
        body = end;
    }
    const name = named(command, options);
    const words = !name && BY_TEXT.has(command) ? opening(text, body) : '';
    return { command, object: [kind, name || (words && `“${words}”`)].filter(Boolean).join(' ') };
}

/** The source in error, on one line and cut short; '' where the object's name, whose command begins
 * at `command`, says it, and where the problem stands between two characters. */
export const problemSource = (
    text: string,
    { from, to }: Pick<Problem, 'from' | 'to'>,
    command: number | undefined,
) => (from === command ? '' : cut(text.slice(from, Math.min(to, from + 400)), 48));
