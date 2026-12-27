// The selection slice's one writer (docs/EDITOR_APP.md "One state owner"). The page's or the
// source's text selection reports its format state, and the page whether it holds a caret or a
// range; the canvas and Layers report the selected object, re-resolved by owner key against each
// publication they read. The latest choice is the subject: selecting text makes text the subject,
// selecting another object the object; the same object read again under a new publication updates
// it without taking the subject back. An object no longer in the publication clears it. An object
// in text, written or made by a call (chosen in Layers or by its handle), is the subject until
// another is chosen.
import { objectByKey } from '../edits/object_change';
import type { PublishingState } from '../protocol';
import type {
    Formats,
    InTextSubject,
    MadeSubject,
    ObjectSubject,
    SelectionState,
    Subject,
} from '../state/slices';
import type { Writer } from '../state/store';

/** The selected object, by the owner key `key` in the graph last read (under `publication`), as
 * the selection's subject: what it is and its page. Null without a selection or a complete graph
 * holding it. */
export function objectSubject(
    graph: PublishingState | null,
    key: string,
    publication: string,
    pageId?: string,
): ObjectSubject | null {
    if (graph?.outcome === 0 && key.startsWith('#')) {
        const node = Number(key.slice(1));
        const row = graph.nodes[node];
        if (row?.use && graph.owners[row.artwork!].id.startsWith('@')) return null;
        if (row?.kind === 'group' || row?.use) {
            const page = graph.pages.findIndex((p) => p.id === pageId);
            if (page < 0 || !graph.layers.some((l) => l.node === node && l.page === page))
                return null;
            return row.use
                ? {
                      kind: 'object',
                      artworkUse: true,
                      key,
                      what: 'Artwork',
                      page: page + 1,
                      publication,
                  }
                : { kind: 'object', group: true, key, what: 'Group', page: page + 1, publication };
        }
    }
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
const subjectOf = (text: boolean, page: boolean, object: Subject | null): Subject =>
    text ? { kind: 'text', page } : (object ?? { kind: 'nothing' });

/** The same object, read under the same publication. */
const sameObject = <S extends ObjectSubject | InTextSubject | MadeSubject>(
    a: S | null,
    b: S | null,
) =>
    a?.kind === b?.kind &&
    a?.key === b?.key &&
    a?.what === b?.what &&
    a?.page === b?.page &&
    a?.publication === b?.publication &&
    (a?.kind !== 'object' ||
        b?.kind !== 'object' ||
        (a.decoration === b.decoration &&
            a.rows?.length === b.rows?.length &&
            !a.rows?.some((key, i) => key !== b.rows?.[i])));

// What the selection holds. A text range; the page's text holds a caret or a range; the person
// placed the caret in Source since another subject was chosen; the object chosen on the canvas or
// in Layers, and the object in text chosen since the canvas or Layers last chose another object.
type Held = {
    formats: Formats;
    object: ObjectSubject | null;
    inText: InTextSubject | MadeSubject | null;
    text: boolean;
    onPage: boolean;
    inSource: boolean;
    page: string;
    write(): void;
};

const holdsText = (h: Held) => h.text || h.onPage || h.inSource;
const dropText = (h: Held) => (h.text = h.onPage = h.inSource = false);

/** The text selection's format state: `none` without a range or a page's caret, `busy` while a new
 * range's is asked. A range the person chose makes text the subject; one read later (`chosen`
 * false: once the session is free, a focus given back) takes no subject chosen since. */
function showFormats(h: Held, next: Formats, chosen: boolean) {
    if (next.state === 'none' || (next.state === 'ready' && next.caret)) h.text = false;
    else if (chosen && (next.state === 'busy' || h.formats.state === 'none')) h.text = true;
    h.formats = next;
    h.write();
}

/** The canvas or Layers selection, or null when no object is selected; `chosen` when the person
 * selected it now (even the object already held), not a re-read. */
function chooseObject(h: Held, next: ObjectSubject | null, chosen: boolean) {
    if (sameObject(next, h.object) && !(chosen && (holdsText(h) || h.inText))) return;
    if (next && (chosen || next.key !== h.object?.key)) {
        dropText(h);
        h.inText = null;
    }
    h.object = next;
    h.write();
}

/** The object in text Layers or its handle chose (`chosen`), or the one held read again under a
 * new publication; null clears it. A re-read of another one changes nothing. */
function chooseInText(h: Held, next: InTextSubject | MadeSubject | null, chosen: boolean) {
    if (sameObject(next, h.inText) && !(chosen && holdsText(h))) return;
    if (!chosen && next && next.key !== h.inText?.key) return;
    if (next && chosen) dropText(h);
    h.inText = next;
    h.write();
}

/** The page Properties shows, by its id in the graph last read; `chosen` when the person chose it
 * (in Pages, or File › Document Settings), which makes it the subject: nothing else is selected. */
function choosePage(h: Held, id: string, chosen: boolean) {
    if (id === h.page && !(chosen && (holdsText(h) || h.object || h.inText))) return;
    h.page = id;
    if (chosen) {
        dropText(h);
        h.object = h.inText = null;
    }
    h.write();
}

export function createSelection(writer: Writer<SelectionState>) {
    const h: Held = {
        formats: { state: 'none' },
        object: null,
        inText: null,
        text: false,
        onPage: false,
        inSource: false,
        page: '',
        write() {
            // Source's caret placed since the page's is the subject, the page's caret still shown.
            const subject = subjectOf(holdsText(h), h.onPage && !h.inSource, h.inText ?? h.object);
            writer.set({ formats: h.formats, subject, page: h.page });
        },
    };
    return {
        formats: (next: Formats, chosen = true) => showFormats(h, next, chosen),
        object: (next: ObjectSubject | null, chosen = false) => chooseObject(h, next, chosen),
        inText: (next: InTextSubject | MadeSubject | null, chosen = false) =>
            chooseInText(h, next, chosen),
        /** The person placed the caret in Source: its text is the subject. */
        source() {
            if (h.inSource) return;
            h.inSource = true;
            h.write();
        },
        /** Whether the page's text holds a caret or a range. */
        caret(present: boolean) {
            if (present === h.onPage && !(present && h.inSource)) return;
            h.onPage = present;
            if (present) h.inSource = false; // The page took the text from Source.
            h.write();
        },
        page: (id: string, chosen = false) => choosePage(h, id, chosen),
    };
}

/** A single layer can show its object. A multiple selection and a locked row still have
 * their own subject, with no editable canvas handle. */
export function rowsSubject(
    graph: PublishingState,
    selectedObject: string,
    readPublication: string,
    selectedPage: string,
    rows: readonly string[],
): ObjectSubject {
    const single = objectSubject(graph, selectedObject, readPublication, selectedPage);
    return single
        ? { ...single, rows }
        : {
              kind: 'object' as const,
              key: '',
              what: rows.length === 1 ? 'Layer' : rows.length + ' objects',
              page: graph.pages.findIndex((p) => p.id === selectedPage) + 1,
              publication: readPublication,
              rows,
          };
}
