// What an object of the page tree is called where the editor names it: its own name, or what it is
// when it has none.
import type { PublishingState } from '../protocol';

const capital = (word: string) => word.charAt(0).toUpperCase() + word.slice(1);

/** What a drawn shape is: a drawn outline by its declared name, or a boolean by its operation. */
function shapeName(shape: PublishingState['graphics'][number] | undefined) {
    if (shape?.shape !== 'shape') return capital(shape?.shape ?? 'rectangle');
    return ['union', 'intersect', 'subtract'].includes(shape.outline)
        ? capital(shape.outline)
        : shape.outline || 'Shape';
}

/** Node `at`'s name: its id, or `Group`, `Image river.png`, `Rectangle`. `source` reads an image's
 * own call, which names its file. */
export function nodeName(
    graph: PublishingState,
    at: number,
    source: (start: number, length: number) => string = () => '',
) {
    const node = graph.nodes[at]!;
    if (node.id) return node.id;
    if (node.kind === 'group') return 'Group';
    if (node.kind === 'image') {
        const spelled = source(node.reveal.start, node.reveal.length);
        const file = /^\\image\(\s*"([^"\\]*)"/.exec(spelled)?.[1];
        return file ? `Image ${file.slice(file.lastIndexOf('/') + 1)}` : 'Image';
    }
    if (node.kind === 'graphic') return shapeName(graph.graphics.find((row) => row.node === at));
    if (node.kind === 'instance')
        return node.artwork === undefined ? 'Artwork' : graph.owners[node.artwork]!.id;
    return node.label ? 'Label' : capital(node.kind);
}
