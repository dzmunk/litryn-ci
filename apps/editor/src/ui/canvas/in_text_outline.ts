// The outline round an object in text chosen in Layers, at the caret or on the page, drawn whatever
// the tool, a pixel wide at any zoom; its handles (in_text_handles.ts, free_handles.ts) load with
// the frame mode's tools. A line has none: its two end grips show it chosen, never a box. One a
// call made shows this outline alone: nothing on the page changes it.
import { chosenKey, type EditorState } from '../../state/slices';
import { onChange, type Store } from '../../state/store';
import { paintedBox, setAttributes, svgFactory } from './svg';

/** A selection can come from Layers or the text caret, with no focused handle. Keep the
 * visible choice independent of tool installations and leave all pointer input alone. */
export function inTextOutline() {
    let outline: SVGRectElement | null = null;
    return (root: Document | null, { selection: { subject }, publication }: EditorState) => {
        // While a change to the object is made, its outline stays: on the page shown, then on the
        // page that replaces it, around the same object, until the selection is bound to the new
        // publication. It never blinks out between them.
        const chosen = subject.kind === 'in-text' || subject.kind === 'made' ? subject : null;
        const changing =
            !!chosen &&
            chosen.publication !== publication.id &&
            outline?.dataset.chosenInText === chosen.key;
        if (changing && outline!.isConnected) return;
        outline?.remove();
        outline = null;
        if (
            !root ||
            !chosen ||
            (chosen.kind === 'in-text' && chosen.what === 'Line') ||
            (!changing && chosen.publication !== publication.id)
        )
            return;
        const shape = root.querySelector<SVGGElement>(`g[data-object="${CSS.escape(chosen.key)}"]`);
        const page = shape?.closest<SVGSVGElement>('svg.page');
        if (!shape || !page) return;
        const box = paintedBox(page, shape);
        if (!box) return;
        outline = svgFactory(root)('rect');
        setAttributes(outline, {
            ...box,
            'data-chosen-in-text': chosen.key,
            'pointer-events': 'none',
            fill: 'none',
            stroke: '#2254a2',
            'stroke-width': '1',
            'vector-effect': 'non-scaling-stroke',
            'aria-hidden': 'true',
        });
        page.append(outline);
    };
}

/** The canvas's port to the object in text chosen (installation.ts `chosenInText`). */
export const chosenInText =
    (store: Store<EditorState>) => (signal: AbortSignal, follow: (key: string) => void) => {
        const stop = store.watch((s) => chosenKey(s.selection.subject) ?? '', follow);
        signal.addEventListener('abort', stop, { once: true });
    };

/** Runs `run` each time another object in text is chosen, written or one a call made. The one
 * chosen, read again under a new publication, is chosen no more than it was: it takes nothing back
 * from a group pressed since, whose row Layers is still to choose (publishing.ts). */
export const onChosenInText = (store: Store<EditorState>, run: () => void) =>
    onChange(
        store,
        (s) => chosenKey(s.selection.subject),
        (key) => void (key !== null && run()),
    );
