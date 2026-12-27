// The document's layers as Properties › Layers shows them with nothing selected (LANGUAGE §4,
// PUBLISHING "Layers"): top first, each with whether it is left out of output, read from
// the document's last publishing graph, which stands while the next revision's is read.
import type { EditorState } from '../../state/slices';

export interface LayerFacts {
    /** The document the layers were read for. */
    document: string;
    /** Top first. */
    layers: readonly { name: string; nonPrinting: boolean }[];
}

/** The document's layers, or null before its graph is read. The last reading stands while the
 * next is read, so the section neither goes nor rebuilds its rows after each edit. */
export function layerFacts(state: EditorState): LayerFacts | null {
    const read = state.model.publishing;
    const { document } = state.session;
    if (!read || read.key.document !== document) return null;
    return { document, layers: [...(read.graph.documentLayers ?? [])].reverse() };
}

export const sameLayers = (a: LayerFacts | null, b: LayerFacts | null) =>
    a === b || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));
