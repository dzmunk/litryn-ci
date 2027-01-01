// A document can keep its own revision while an edit to a library changes the model.
// The graph and settings depend on those sources. A page selection also needs its publication.
import type { ModelKey, ModelSources } from '../state/slices';
import type { SessionService } from './session';

export function modelKey(current: SessionService['current']): ModelKey | null {
    if (!current) return null;
    const { document, revision, libraryGeneration, artifact } = current;
    return { document, revision, libraryGeneration, publication: artifact?.publication ?? '' };
}

export const sameSources = (a: ModelSources, b: ModelSources) =>
    a.document === b.document &&
    a.revision === b.revision &&
    a.libraryGeneration === b.libraryGeneration;

export const sameModel = (a: ModelKey, b: ModelKey) =>
    sameSources(a, b) && a.publication === b.publication;
