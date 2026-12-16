// The Outline's panel, whose code loads when its tab first shows or when a figure on the page is
// first clicked, which it then shows in Source (outline_panel.ts). Until then no outline is read.
import { $ } from './dom';
import type { OutlinePorts } from './outline_panel';
import { loadPart } from './state/code_parts';
import { whenShown } from './ui/kit/dom';

type OutlinePanel = ReturnType<typeof import('./outline_panel').createOutlinePanel>;

// The figure under a click: painted objects take no pointer events, so the place decides.
function figureAt(frame: Document, event: MouseEvent) {
    const painted = [...frame.querySelectorAll('[data-figure]')].find((figure) => {
        const box = figure.getBoundingClientRect();
        const { clientX: x, clientY: y } = event;
        return x >= box.left && x <= box.right && y >= box.top && y <= box.bottom;
    });
    return painted?.getAttribute('data-figure') ?? '';
}

export function mountOutline(ports: OutlinePorts) {
    let panel: OutlinePanel | null = null,
        loading: Promise<OutlinePanel> | null = null,
        frame: Document | null = null;
    const load = () =>
        (loading ??= loadPart(() => import('./outline_panel')).then(({ createOutlinePanel }) => {
            panel = createOutlinePanel(ports);
            panel.sync();
            return panel;
        }));
    whenShown($('outline-panel'), () => void load().catch(() => undefined));
    return {
        /** Follows the page's figures; once loaded, reads the index (outline_panel.ts). */
        sync() {
            const shown = ports.frame.contentDocument ?? null;
            if (shown && shown !== frame) {
                frame = shown;
                shown.addEventListener('click', (event) => {
                    const figure = figureAt(shown, event);
                    if (panel) panel.figureClicked(figure);
                    else if (figure)
                        void load().then(
                            (p) => p.figureClicked(figure),
                            () => undefined,
                        );
                });
            }
            panel?.sync();
        },
    };
}
