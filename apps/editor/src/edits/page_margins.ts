// The page preview shades the body while a header or footer has the caret. During typing the
// last graph of this document still supplies its geometry. Only the publication-bound edit
// command and the session can decide which copy may be changed.
import type { ExactInches } from '../protocol';
import type { EditorState } from '../state/slices';

const inches = (q: ExactInches) => Number(q.numerator) / Number(q.denominator);

export function pageMargins(state: EditorState, page: number) {
    const read = state.model.publishing;
    if (read?.graph.outcome !== 0 || read.key.document !== state.session.document) return null;
    const paper = read.graph.pages[page];
    if (!paper) return null;
    const [top, right, bottom, left] = paper.margins;
    return {
        width: inches(paper.width),
        height: inches(paper.height),
        top: inches(top!),
        right: inches(right!),
        bottom: inches(bottom!),
        left: inches(left!),
    };
}
