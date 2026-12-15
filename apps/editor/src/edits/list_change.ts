// The options of the list round the caret's paragraph that Properties for text writes (LANGUAGE
// §6 "Lists", §8): a bulleted list's marker and marker gap and a numbered list's numbering, each
// spelled as Source writes it and written on the `\list` by the paragraph's own-fields operation.
// An empty field removes the option, so the list's style or the document's value applies again.
import { say } from '../messages/say';

/** A list option Properties for text shows. */
export type ListField = 'marker' | 'marker-gap' | 'numbering';

export const LIST_FIELDS: readonly { name: ListField; label: string; placeholder: string }[] = [
    { name: 'marker', label: 'Marker', placeholder: '•' },
    { name: 'marker-gap', label: 'Marker gap', placeholder: 'e.g. 6pt' },
    { name: 'numbering', label: 'Numbering', placeholder: 'arabic, roman, alpha or "({n})"' },
];

const NUMBERINGS = /^(?:arabic|roman|upper-roman|alpha|upper-alpha|symbols|none)$/;
const LENGTH = /^(?:\d+(?:\.\d*)?|\.\d+)(pt|mm|cm|in|pc)?$/;

/** A string as Source writes it. */
const quoted = (text: string) => JSON.stringify(text);

/** A written value as the field shows it: a string's text, any other value as written. */
export function listShown(written: string | null) {
    const text = (written ?? '').trim();
    if (!/^".*"$/s.test(text)) return text;
    try {
        const value: unknown = JSON.parse(text);
        return typeof value === 'string' ? value : text;
    } catch {
        return text;
    }
}

/** What typing `typed` into `field` writes on the list ('' removes it), or why it is refused. */
export function listSpelling(field: ListField, typed: string): { value: string } | string {
    const text = field === 'marker' ? typed : typed.trim();
    if (!text) return { value: '' };
    if (field === 'marker')
        return new TextEncoder().encode(text).length > 15
            ? say('edits.marker-length')
            : { value: quoted(text) };
    if (field === 'marker-gap') {
        const length = LENGTH.exec(text);
        // A bare number is points; a typed unit is kept.
        return length ? { value: length[1] ? text : `${text}pt` } : say('edits.marker-gap');
    }
    if (NUMBERINGS.test(text)) return { value: text };
    return /\{n(?::[iIaA*])?\}/.test(text)
        ? { value: quoted(text) }
        : say('edits.numbering-choice', { n: '{n}' });
}
