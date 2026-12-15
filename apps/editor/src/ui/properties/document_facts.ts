// The document's own declarations as Properties shows them with nothing selected: its identity,
// paper colour, slug and CMYK profile (LANGUAGE §7, §5) and its baseline grid (§4), from the
// publishing graph read for the current document.
import type { ExactInches } from '../../protocol';
import type { EditorState } from '../../state/slices';

export interface DocumentFacts {
    title: string;
    author: string;
    description: string;
    keywords: string;
    /** The profile's project path; empty for device CMYK. */
    cmykProfile: string;
    /** The grid in points (`12`, `12.5`); empty without one. */
    gridIncrement: string;
    gridStart: string;
    /** The paper colour's name; empty for white. */
    paper: string;
    /** The slug in inches; empty without one. */
    slug: string;
}

/** An exact length in points (or inches, `scale` 1), to six decimals, or as a fraction; empty for
 * none. */
function points(value: ExactInches | undefined, scale = 72n): string {
    if (!value || value.numerator === '0') return '';
    const n = BigInt(value.numerator) * scale,
        d = BigInt(value.denominator);
    if (n % d === 0n) return String(n / d);
    for (let places = 1n, scale = 10n; places <= 6n; ++places, scale *= 10n)
        if ((n * scale) % d === 0n) {
            const whole = (n * scale) / d;
            return `${whole / scale}.${String(whole % scale).padStart(Number(places), '0')}`;
        }
    return `${n}/${d}`;
}

/** The facts of the session's document, or null before its graph is read or while it is refused. */
export function documentFacts(state: EditorState): DocumentFacts | null {
    const read = state.model.publishing;
    if (!read || read.key.document !== state.session.document || read.graph.outcome !== 0)
        return null;
    const { identity, baselineGrid } = read.graph;
    return {
        title: identity?.title ?? '',
        author: identity?.author ?? '',
        description: identity?.description ?? '',
        keywords: identity?.keywords ?? '',
        cmykProfile: identity?.cmykProfile ?? '',
        gridIncrement: points(baselineGrid?.increment),
        gridStart: points(baselineGrid?.start),
        paper: read.graph.paper?.name ?? '',
        // The document's slug, as its pages have it.
        slug: points(read.graph.pages?.[0]?.slug[0], 1n),
    };
}

/** Facts compare by value, so a re-read graph with the same declarations renders nothing. */
export const sameFacts = (a: DocumentFacts | null, b: DocumentFacts | null) =>
    a === b ||
    (!!a && !!b && (Object.keys(a) as (keyof DocumentFacts)[]).every((k) => a[k] === b[k]));
