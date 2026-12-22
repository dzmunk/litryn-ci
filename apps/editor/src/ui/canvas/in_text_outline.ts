// The outline round an object in text chosen in Layers or at the caret, drawn whatever the tool;
// its handles (in_text_handles.ts) load with the frame mode's tools.
import type { EditorState } from '../../state/slices';
import { paintedBox, setAttributes, svgFactory } from './svg';

/** A selection can come from Layers or the text caret, with no focused handle. Keep the
 * visible choice independent of tool installations and leave all pointer input alone. */
export function inTextOutline() {
    let outline: SVGRectElement | null = null;
    return (root: Document | null, { selection: { subject }, publication }: EditorState) => {
        // While a change to the object is made, its outline stays: on the page shown, then on the
        // page that replaces it, around the same object, until the selection is bound to the new
        // publication. It never blinks out between them.
        const changing =
            subject.kind === 'in-text' &&
            subject.publication !== publication.id &&
            outline?.dataset.chosenInText === subject.key;
        if (changing && outline!.isConnected) return;
        outline?.remove();
        outline = null;
        if (
            !root ||
            subject.kind !== 'in-text' ||
            (!changing && subject.publication !== publication.id)
        )
            return;
        const shape = root.querySelector<SVGGElement>(
            `g[data-object="${CSS.escape(subject.key)}"]`,
        );
        const page = shape?.closest<SVGSVGElement>('svg.page');
        if (!shape || !page) return;
        const box = paintedBox(page, shape);
        if (!box) return;
        outline = svgFactory(root)('rect');
        setAttributes(outline, {
            ...box,
            'data-chosen-in-text': subject.key,
            'pointer-events': 'none',
            fill: 'none',
            stroke: '#2254a2',
            'stroke-width': '0.03125',
            'aria-hidden': 'true',
        });
        page.append(outline);
    };
}
