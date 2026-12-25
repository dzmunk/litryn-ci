// A document's swatches: the colours a paint field offers and the Swatches tab lists.
import { paintOf, releaseColours } from '../../edits/paint_values';
import type { EditorState } from '../../state/slices';
import type { Swatch } from '../kit/colour_well';

/** The built-in colours, then the document's own colours and gradients by name. */
export function swatchesOf(state: EditorState): Swatch[] {
    const graph = state.model.publishing?.graph;
    const paper = graph?.paper ? `#${graph.paper.rgb.toString(16).padStart(6, '0')}` : '#fff';
    const own = (graph?.values ?? []).flatMap((v) => {
        const colour = paintOf(v.spelled);
        return colour ? [{ name: v.id, colour }] : [];
    });
    return [
        { name: 'black', colour: '#000' },
        { name: 'white', colour: '#fff' },
        { name: 'paper', colour: paper },
        ...releaseColours(graph?.values ?? []).map(({ id, paint }) => ({
            name: id,
            colour: paint,
        })),
        ...own,
    ];
}
