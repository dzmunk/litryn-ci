// The headers and footers Properties shows with nothing selected, and Insert › Page Number, Header
// and Footer write (LANGUAGE "Headers and footers"): for the current page, the document's, its
// paginate's or its own page's `header:` and `footer:` as written, by slot, from the publishing
// graph read for the current document.
import { producerName } from './pages';
import { say } from '../messages/say';
import type { MarginSlot, PublishingState } from '../protocol';
import type { EditorState } from '../state/slices';

export type MarginField = 'header' | 'footer';
/** The slots of a value: the value itself, then its keys first, left, right and rest. */
const SLOT_KEYS = ['', 'first', 'left', 'right', 'rest'] as const;

/** One owner's value of one field, as written: by slot, or null where it writes none an editor can
 * show (another value, a text the field cannot hold). */
type Written = MarginSlot[] | null;

export interface MarginOwner {
    /** The page or paginate; empty for the document. */
    id: string;
    kind: 'document' | 'paginate' | 'page';
    name: string;
    header: Written;
    footer: Written;
}

export interface HeaderFooterFacts {
    /** The document, then the page's paginate, its own \page or both, nearest last. */
    owners: MarginOwner[];
    /** Pages have sides: `left` and `right` apply. */
    sides: boolean;
    /** The owner (an index into `owners`) and slot of the header and footer the page shows, as
     * the graph reads them; null where none writes one. */
    shown: Record<MarginField, { owner: number; slot: number } | null>;
}

const UNSET: MarginSlot[] = [null, null, null, null, null];

function written(graph: PublishingState, owner: 'document' | 'flow' | 'page', index: number) {
    const fields: Record<MarginField, Written> = { header: UNSET, footer: UNSET };
    for (const m of graph.margins) {
        if (m.owner !== owner || m.index !== index) continue;
        fields[m.field] = m.slots.some((slot) => slot.kind === 'other')
            ? null
            : m.slots.map((slot) =>
                  slot.kind === 'unset'
                      ? null
                      : slot.kind === 'none'
                        ? 'none'
                        : { text: slot.text },
              );
    }
    return fields;
}

/** The facts of the current page's owners, or null before the graph holding it is read. */
export function headerFooterFacts(state: EditorState): HeaderFooterFacts | null {
    const read = state.model.publishing;
    if (!read || read.key.document !== state.session.document || read.graph.outcome !== 0)
        return null;
    const graph = read.graph;
    const owners: MarginOwner[] = [
        { id: '', kind: 'document', name: 'Document', ...written(graph, 'document', 0) },
    ];
    const index = graph.pages.findIndex((p) => p.id === state.selection.page);
    const page = index < 0 ? null : graph.pages[index]!;
    const paginate = (flow: number): MarginOwner => ({
        id: graph.flows[flow]!.id,
        kind: 'paginate',
        name: producerName(graph, graph.flows[flow]!.id),
        ...written(graph, 'flow', flow),
    });
    // The levels the graph reads (LANGUAGE "Headers and footers"): a page written in a
    // paginate's text has that paginate's between the document's and its own.
    let at: Record<'document' | 'paginate' | 'owner', number> = {
        document: 0,
        paginate: -1,
        owner: 0,
    };
    if (page?.flow !== null && page?.flow !== undefined) {
        owners.push(paginate(page.flow));
        at = { document: 0, paginate: -1, owner: 1 };
    } else if (page && page.opening !== 'blank') {
        if (page.written !== null) owners.push(paginate(page.written));
        owners.push({
            id: page.id,
            kind: 'page',
            name: producerName(graph, page.id),
            ...written(graph, 'page', index),
        });
        at = { document: 0, paginate: page.written !== null ? 1 : -1, owner: owners.length - 1 };
    }
    const shown = (field: MarginField) => {
        const from = page?.shows[field];
        return from && at[from.level] >= 0 ? { owner: at[from.level], slot: from.slot } : null;
    };
    return {
        owners,
        sides: graph.pages.some((p) => p.side !== null),
        shown: { header: shown('header'), footer: shown('footer') },
    };
}

/** The owner whose header or footer the current page shows (LANGUAGE "Headers and footers"), as
 * the graph reads it; the document where none writes one. An index into the facts' owners. */
export const marginOwner = (facts: HeaderFooterFacts, field: MarginField) =>
    facts.shown[field]?.owner ?? 0;

/** The text a page of the given slot shows from the owners up to `upto`, nearer replacing
 * further as LANGUAGE merges them: a record the keys it names, any other value every key. */
export function inherited(owners: MarginOwner[], upto: number, field: MarginField, slot: number) {
    const keys: (MarginSlot | undefined)[] = [undefined, undefined, undefined, undefined];
    for (let i = 0; i < upto; ++i) {
        const value = owners[i]![field];
        if (!value) continue;
        if (value[0] !== null) keys.fill(value[0]);
        else value.slice(1).forEach((key, k) => key !== null && (keys[k] = key));
    }
    // The value's slot shows what most pages take: `rest`, else a side's.
    const shown = slot ? keys[slot - 1] : (keys[3] ?? keys[2] ?? keys[1]);
    return shown && shown !== 'none' ? shown.text : '';
}

/** Facts compare by value, so a re-read graph with the same values renders nothing. */
export const sameHeaderFooter = (a: HeaderFooterFacts | null, b: HeaderFooterFacts | null) =>
    JSON.stringify(a) === JSON.stringify(b);

/** Read-only text repeated by a page. An overset header or footer needs more room in the
 * margin. For other artwork, show the frame that owns the text. */
export function repeatedTextStatus(report: { id: string; overset: boolean | null }) {
    const margin = /(?:^|\/)@(header|footer)\d+$/.exec(report.id)?.[1];
    if (margin && report.overset === true)
        return say('publishing.margin-overset', {
            story: margin === 'header' ? 'A header' : 'A footer',
        });
    return say(
        report.overset === true
            ? 'publishing.repeat-overset'
            : report.overset === false
              ? 'publishing.repeat-fits'
              : 'publishing.repeat-composing',
        { story: report.id },
    );
}
