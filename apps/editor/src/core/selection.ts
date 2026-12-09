// The selection slice's one writer (docs/EDITOR_APP.md "One state owner"). The page's or the
// source's text selection reports its format state, and the page whether it holds a caret or a
// range; the canvas and Layers report the selected object, re-resolved by owner key against each
// publication they read. The latest choice is the subject: selecting text makes text the subject,
// selecting another object the object; the same object read again under a new publication updates
// it without taking the subject back. An object no longer in the publication clears it.
import { objectByKey } from '../edits/object_change';
import type { PublishingState } from '../protocol';
import type { Formats, ObjectSubject, SelectionState, Subject } from '../state/slices';
import type { Writer } from '../state/store';

/** The selected object, by the owner key `key` in the graph last read (under `publication`), as
 * the selection's subject: what it is and its page. Null without a selection or a complete graph
 * holding it. */
export function objectSubject(
    graph: PublishingState | null,
    key: string,
    publication: string,
): ObjectSubject | null {
    const object = graph?.outcome === 0 && key ? objectByKey(graph, key) : undefined;
    if (!object) return null;
    const shape = 'shape' in object ? object.shape : '';
    const what =
        'story' in object
            ? 'Text frame'
            : 'digest' in object
              ? 'Image'
              : shape.charAt(0).toUpperCase() + shape.slice(1);
    return { kind: 'object', key, what, page: object.page + 1, publication };
}

/** Text when the person's text selection is the subject, else the object, else nothing. */
const subjectOf = (text: boolean, page: boolean, object: ObjectSubject | null): Subject =>
    text ? { kind: 'text', page } : (object ?? { kind: 'nothing' });

/** The same object, read under the same publication. */
const sameObject = (a: ObjectSubject | null, b: ObjectSubject | null) =>
    a?.key === b?.key &&
    a?.what === b?.what &&
    a?.page === b?.page &&
    a?.publication === b?.publication;

export function createSelection(writer: Writer<SelectionState>) {
    let formats: Formats = { state: 'none' };
    let object: ObjectSubject | null = null;
    // A text range; the page's text holds a caret or a range; the person placed the caret in
    // Source since another subject was chosen.
    let text = false,
        onPage = false,
        inSource = false,
        page = '';
    const write = () => {
        // Source's caret placed since the page's is the subject, the page's caret still shown.
        const subject = subjectOf(text || onPage || inSource, onPage && !inSource, object);
        writer.set({ formats, subject, page });
    };
    return {
        /** The text selection's format state: `none` without a range, `busy` while a new range's
         * is asked. A range the person chose makes text the subject; one read later (`chosen`
         * false: once the session is free, a focus given back) takes no subject chosen since. */
        formats(next: Formats, chosen = true) {
            if (next.state === 'none') text = false;
            else if (chosen && (next.state === 'busy' || formats.state === 'none')) text = true;
            formats = next;
            write();
        },
        /** The canvas or Layers selection, or null when no object is selected; `chosen` when the
         * person selected it now (even the object already held), not a re-read. */
        object(next: ObjectSubject | null, chosen = false) {
            if (sameObject(next, object) && !(chosen && (text || onPage || inSource))) return;
            if (next && (chosen || next.key !== object?.key)) text = onPage = inSource = false;
            object = next;
            write();
        },
        /** The person placed the caret in Source: its text is the subject. */
        source() {
            if (inSource) return;
            inSource = true;
            write();
        },
        /** Whether the page's text holds a caret or a range. */
        caret(present: boolean) {
            if (present === onPage && !(present && inSource)) return;
            onPage = present;
            if (present) inSource = false; // The page took the text from Source.
            write();
        },
        /** The page Properties shows, by its id in the graph last read; `chosen` when the person
         * chose it (in Pages, or File › Document Settings), which makes it the subject: nothing
         * else is selected. */
        page(id: string, chosen = false) {
            const held = text || onPage || inSource || object;
            if (id === page && !(chosen && held)) return;
            page = id;
            if (chosen) {
                text = onPage = inSource = false;
                object = null;
            }
            write();
        },
    };
}
