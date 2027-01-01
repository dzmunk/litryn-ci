// The Outline's panel, whose code loads when its tab first shows or when a figure on the page is
// first clicked, which it then shows in Source (outline_panel.ts); code that could not load is
// fetched again at the next. Until then no outline is read.
import { $ } from './dom';
import type { OutlinePorts } from './outline_panel';
import { heldPart, loadPart } from './state/code_parts';
import { whenShown } from './ui/kit/dom';

type OutlinePanel = ReturnType<typeof import('./outline_panel').createOutlinePanel>;

// The figure under a click: painted objects take no pointer events, so the place decides. The
// release of a drag, which went from its press `down` by a sixteenth of an inch on the figure's
// page, where the canvas starts a drag, clicks none.
function figureAt(frame: Document, event: MouseEvent, down: { x: number; y: number } | null) {
    const { clientX: x, clientY: y } = event;
    const painted = [...frame.querySelectorAll<SVGGraphicsElement>('[data-figure]')].find(
        (figure) => {
            const box = figure.getBoundingClientRect();
            return x >= box.left && x <= box.right && y >= box.top && y <= box.bottom;
        },
    );
    const inch = painted?.ownerSVGElement?.getScreenCTM()?.a ?? 96;
    if (down && Math.hypot(x - down.x, y - down.y) >= inch / 16) return '';
    return painted?.getAttribute('data-figure') ?? '';
}

export function mountOutline(ports: OutlinePorts) {
    let panel: OutlinePanel | null = null,
        frame: Document | null = null;
    const load = heldPart(() =>
        loadPart(() => import('./outline_panel')).then(({ createOutlinePanel }) => {
            panel = createOutlinePanel(ports);
            panel.sync();
            return panel;
        }),
    );
    whenShown($('outline-panel'), load);
    return {
        /** The source of the entry shown chosen (outline_panel.ts); null for none. */
        chosen: () => panel?.chosen() ?? null,
        /** Follows the page's figures; once loaded, reads the index (outline_panel.ts). */
        sync() {
            const shown = ports.frame.contentDocument ?? null;
            if (shown && shown !== frame) {
                frame = shown;
                // A press or a key since a click drops it, if it still waits for the page; the
                // click a press makes is its own.
                let down: { x: number; y: number } | null = null,
                    presses = 0;
                const view = shown.defaultView;
                const drop = () => {
                    presses++;
                    panel?.figureClicked('');
                };
                view?.addEventListener(
                    'pointerdown',
                    (event) => {
                        down = { x: event.clientX, y: event.clientY };
                        drop();
                    },
                    { capture: true },
                );
                view?.addEventListener('keydown', drop, { capture: true });
                shown.addEventListener('click', (event) => {
                    const figure = figureAt(shown, event, down);
                    const pressed = presses;
                    if (panel) panel.figureClicked(figure);
                    else if (figure)
                        void load().then(
                            (p) => pressed === presses && p.figureClicked(figure),
                            () => undefined,
                        );
                });
            }
            panel?.sync();
        },
    };
}
