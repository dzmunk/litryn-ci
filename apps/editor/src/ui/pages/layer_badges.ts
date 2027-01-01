// A Layers row's badges: what its group does to its children (transform, clip, mask, opacity,
// blend and the effects), a document layer that does not print, and Hide in this workspace.
import type { PublishingState } from '../../protocol';
import { tooltip } from '../kit/tooltip';

type Node = PublishingState['nodes'][number];

function badge(text: string, kind: string, title: string) {
    const span = document.createElement('span');
    span.className = `layer-badge layer-badge-${kind}`;
    span.dataset.test = 'layers.badge';
    span.dataset.badge = kind;
    span.textContent = text;
    tooltip(span, title);
    return span;
}
/** A row's badges for `node` (null for a row no node writes), `off` while hidden here: a line of
 * their own under the name, so the name, Hide and Lock keep the row (layers.css), or none. */
export function badgeLine(node: Node | null, off: boolean): HTMLElement[] {
    const out: HTMLElement[] = [];
    const effects = node?.kind === 'group' || node?.kind === 'instance' ? node.effects : null;
    if (effects?.position || effects?.rotation || effects?.scale)
        out.push(badge('transform', 'effect', 'This group maps its children into its parent.'));
    if (effects?.clip) out.push(badge('clip', 'effect', 'This group clips its children.'));
    if (effects?.mask) out.push(badge('mask', 'effect', 'This group paints through artwork.'));
    if (effects?.opacity)
        out.push(badge('opacity', 'effect', 'This group composites at a constant alpha.'));
    if (effects?.blend)
        out.push(badge('blend', 'effect', 'This group blends into what lies beneath it.'));
    if (effects?.shadow) out.push(badge('shadow', 'effect', 'This group casts a shadow.'));
    if (effects?.glow) out.push(badge('glow', 'effect', 'This group glows around its edges.'));
    if (effects?.feather)
        out.push(badge('feather', 'effect', 'This group fades softly at its edges.'));
    /* Its document layer is listed in non-printing: (LANGUAGE §12), its own or the row's
     * whose child it is. */
    if (node?.nonPrinting)
        out.push(
            badge(
                'non-printing',
                'output',
                'Its document layer does not print: it shows here and is in no export, unlike Hide.',
            ),
        );
    if (off)
        out.push(badge('hidden here', 'hidden', 'Temporary, in this workspace. Still exported.'));
    if (!out.length) return [];
    const line = document.createElement('span');
    line.className = 'layers__badges';
    line.append(...out);
    return [line];
}
