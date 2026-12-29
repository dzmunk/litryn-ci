// The font lists' choices beyond a document's own faces (docs/LANGUAGE.md "Font catalogue"): the
// release's catalogue families, which a document uses by naming one in `font-family` or
// `math-font`; the engine reads (the browser app fetches) the family the first time it is named.

/** A family of the release's font catalogue, or of its fallback (LANGUAGE "Selection"): its
 * name, kind and version. */
export interface CatalogueFamily {
    readonly family: string;
    readonly kind: 'text' | 'sans' | 'mono' | 'maths' | 'fallback';
    readonly version: string;
}

/** The release's catalogue families, as the host lists them (the manifest's policies). */
export function catalogueFamilies(policies: unknown): readonly CatalogueFamily[] {
    const rows: unknown = (policies as { fonts?: unknown } | null)?.fonts;
    if (!Array.isArray(rows)) return [];
    return rows.filter(
        (row: Partial<CatalogueFamily> | null): row is CatalogueFamily =>
            typeof row?.family === 'string' &&
            ['text', 'sans', 'mono', 'maths', 'fallback'].includes(row.kind ?? '') &&
            typeof row.version === 'string',
    );
}

/** The families a font list offers: `own` (the document's, or the default family), then the
 * catalogue's of the list's kind that `own` does not already name. */
export function offeredFamilies(
    own: readonly string[],
    catalogue: readonly CatalogueFamily[],
    maths: boolean,
): string[] {
    const offered = [...own];
    for (const { family, kind } of catalogue)
        if ((kind === 'maths') === maths && !offered.includes(family)) offered.push(family);
    return offered;
}
