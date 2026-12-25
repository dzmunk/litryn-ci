import './image_resolution.css';
import { imageOf } from '../edits/geometry';
import type { PublishingState } from '../protocol';
import type { EditorState } from '../state/slices';

type Resolution = PublishingState['images'][number]['ppi'];

export function selectedResolution(state: EditorState): Resolution {
    const subject = state.selection.subject;
    const read = state.model.publishing;
    if (
        subject.kind === 'object' &&
        subject.key &&
        read?.graph.outcome === 0 &&
        read.key.document === state.session.document &&
        read.key.publication === subject.publication
    )
        return imageOf(read.graph, subject.key)?.ppi;
}

/** Never substitute the file's natural resolution or its worst use elsewhere.
 * The lower axis controls the warning. Keep it legible without colour. */
export function showResolution(element: HTMLElement, ppi: Resolution, compact = false) {
    element.hidden = !ppi;
    if (!ppi) {
        element.textContent = '';
        element.removeAttribute('data-quality');
        return;
    }
    const [x, y] = ppi;
    const least = Math.min(x, y);
    const quality = least < 150 ? 'low' : least < 200 ? 'check' : 'good';
    const value = x === y ? x : `${x} × ${y}`;
    const warning = quality === 'low' ? ' · Low' : quality === 'check' ? ' · Check size' : '';
    element.dataset.quality = quality;
    element.textContent = `${compact ? '' : 'Effective resolution '}${value} ppi${warning}`;
}
