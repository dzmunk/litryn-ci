// The document's layers as Properties › Layers shows them with nothing selected (LANGUAGE §4,
// PUBLISHING "Layers"): top first, each with whether it is left out of output, read from
// the publishing graph of the current revision.
import type { EditorState } from '../../state/slices';

export interface LayerFacts {
    /** The document the layers were read for. */
    document: string;
    /** Top first. */
    layers: readonly { name: string; nonPrinting: boolean }[];
}

/** The current revision's document layers, or null before its graph is read. */
export function layerFacts(state: EditorState): LayerFacts | null {
    const read = state.model.publishing;
    const { document, revision } = state.session;
    if (!read || read.key.document !== document || read.key.revision !== revision) return null;
    return { document, layers: [...(read.graph.documentLayers ?? [])].reverse() };
}

export const sameLayers = (a: LayerFacts | null, b: LayerFacts | null) =>
    a === b || (!!a && !!b && JSON.stringify(a) === JSON.stringify(b));
