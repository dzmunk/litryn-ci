// The page Properties shows with nothing selected (LANGUAGE §7): the page's producer (its own
// \page, or the paginate a generated page comes from) with its numbering, and for a paginate's
// page the paginate's own page box, from the publishing graph read for the current document.
import { lengthTexts, paperIndex, producerName } from '../../edits/pages';
import type { EditorState } from '../../state/slices';

/** The length fields of a paginate, in the order Properties lists them, with the graph's index
 * of each: `lengths` 0 to 6, then `bleed` 0 to 3. */
export const PAGINATE_LENGTHS = [
    ['width', 'Width'],
    ['height', 'Height'],
    ['margin.top', 'Top margin'],
    ['margin.right', 'Right margin'],
    ['margin.bottom', 'Bottom margin'],
    ['margin.left', 'Left margin'],
    ['gutter', 'Gutter'],
    ['bleed.top', 'Top bleed'],
    ['bleed.right', 'Right bleed'],
    ['bleed.bottom', 'Bottom bleed'],
    ['bleed.left', 'Left bleed'],
] as const;
export type PaginateLength = (typeof PAGINATE_LENGTHS)[number][0];

interface PaginateFacts {
    id: string;
    /** Each length field's exact length as spelled (`8.5in`, `210mm`). */
    lengths: Record<PaginateLength, string>;
    /** The named paper, `1` to `8`; `0` for none. */
    size: string;
    columns: string;
    balance: boolean;
    /** Its generated pages. */
    pages: number;
}

export interface PageFacts {
    /** The page's number in page order, from 1. */
    number: number;
    /** What its numbering belongs to: its own \page, or its paginate. */
    owner: string;
    ownerName: string;
    /** The numbering as a style (`roman`), `format` for a format, or '' for none written. */
    numbering: string;
    format: string;
    start: string;
    /** The paginate whose page this is; null for a designed page. */
    paginate: PaginateFacts | null;
}

/** The facts of the page the selection names, or null before the graph holding it is read. */
export function pageFacts(state: EditorState): PageFacts | null {
    const read = state.model.publishing;
    if (!read || read.key.document !== state.session.document || read.graph.outcome !== 0)
        return null;
    const graph = read.graph;
    const index = graph.pages.findIndex((p) => p.id === state.selection.page);
    if (index < 0) return null;
    const page = graph.pages[index]!;
    const flow = page.flow === null ? null : graph.flows[page.flow]!;
    const owner = flow ? flow.id : page.id;
    const written = page.numbering ?? '';
    const format = written.includes('{');
    const lengths = lengthTexts([...(flow?.lengths.slice(0, 7) ?? []), ...(flow?.bleed ?? [])]);
    return {
        number: index + 1,
        owner,
        ownerName: producerName(graph, owner),
        numbering: format ? 'format' : written,
        format: format ? written : '',
        start: page.start ? String(page.start) : '',
        paginate: flow && {
            id: flow.id,
            lengths: Object.fromEntries(
                PAGINATE_LENGTHS.map(([field], i) => [field, lengths[i]]),
            ) as Record<PaginateLength, string>,
            size: String(paperIndex(flow.lengths[0]!, flow.lengths[1]!)),
            columns: String(flow.columns),
            balance: flow.columnBalance,
            pages: flow.occurrences,
        },
    };
}

/** Facts compare by value, so a re-read graph with the same pages renders nothing. */
export const samePage = (a: PageFacts | null, b: PageFacts | null) =>
    JSON.stringify(a) === JSON.stringify(b);
