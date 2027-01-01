// The status bar's zoom: Fit Page and Fit Width, pressed while the zoom follows the pane, and the
// list of them and the scales. A scale the list does not hold (a pinch's) shows as its own entry. A
// choice made with the pointer, or confirmed with Enter or Escape, returns the keyboard to the
// text. Its tooltip names the keys that step it.
import { ZOOM_SCALES } from '../../commands/canvas_view_specs';
import type { ZoomFit } from '../../state/workspace_state';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { tooltip } from '../kit/tooltip';
import { type UiContext, runCommand } from './context';

/** What the zoom can follow, each a button (its hook the command it runs) and an entry of the
 * list. */
const FITS: readonly { fit: ZoomFit; label: string; icon: string; test: string }[] = [
    { fit: 'page', label: 'Fit page', icon: 'fit', test: 'view.fit-page' },
    { fit: 'width', label: 'Fit width', icon: 'move-horizontal', test: 'view.fit-width' },
];

/** A fit's button; the keyboard stays where it was. */
function fitButton(ui: UiContext, { fit, ...shown }: (typeof FITS)[number]) {
    const made = button({
        ...shown,
        iconOnly: true,
        variant: 'quiet',
        onClick: () => runCommand(ui, `view.fit-${fit}`),
    });
    made.addEventListener('pointerdown', (event) => event.preventDefault());
    return made;
}

/** Each fit's entry in the zoom list, the first ones, showing the scale it gives. */
function fitOptions() {
    const options = FITS.map(({ fit }) => {
        const option = make('option');
        option.value = fit;
        return option;
    });
    const show = (scale: string) =>
        FITS.forEach(({ label }, k) => (options[k]!.textContent = `${label} (${scale})`));
    return { options, show };
}

export function createZoom(ui: UiContext) {
    const root = make('span', 'status-bar__zoom');
    const select = make('select', 'status-bar__zoom-select');
    select.dataset.test = 'view.zoom';
    select.setAttribute('aria-label', 'Zoom');
    const keys = (id: string) => ui.commands.present(id, ui.store.get()).shortcut;
    tooltip(select, `Zoom (${keys('view.zoom-in')}, ${keys('view.zoom-out')})`);
    const fits = fitOptions();
    const other = make('option');
    other.hidden = true;
    select.append(...fits.options, other);
    for (const scale of ZOOM_SCALES) {
        const option = make('option', '', `${scale * 100}%`);
        option.value = String(scale);
        select.append(option);
    }
    let pointer = false;
    select.addEventListener('pointerdown', () => (pointer = true));
    select.addEventListener('keydown', (event) => {
        pointer = false;
        if (event.key !== 'Enter' && event.key !== 'Escape') return;
        event.preventDefault();
        ui.events.emit('focus-page');
    });
    select.addEventListener('change', () => {
        const { value } = select;
        runCommand(ui, 'view.zoom', FITS.some(({ fit }) => fit === value) ? value : Number(value));
        if (pointer) ui.events.emit('focus-page');
        pointer = false;
    });
    const [page, width] = FITS.map((fit) => fitButton(ui, fit));
    root.append(page!, select, width!);
    const destroy = ui.store.watch(
        (s) => s.workspace,
        (w) => {
            const value = w.fit ?? String(w.zoom),
                shown = `${Math.round(w.zoom * 100)}%`;
            other.hidden = !!w.fit || ZOOM_SCALES.some((scale) => String(scale) === value);
            if (!other.hidden) {
                other.value = value;
                other.textContent = shown;
            }
            if (select.value !== value) select.value = value;
            fits.show(shown);
            page!.setAttribute('aria-pressed', String(w.fit === 'page'));
            width!.setAttribute('aria-pressed', String(w.fit === 'width'));
        },
    );
    return { root, destroy };
}
