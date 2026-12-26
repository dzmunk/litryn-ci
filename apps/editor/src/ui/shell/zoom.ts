// The status bar's zoom: a scale, or the width of the pane, and the Fit Width toggle. A scale
// the menu does not list (Fit Page's) shows as its own entry. A choice made with the pointer, or
// confirmed with Enter or Escape, returns the keyboard to the text. Its tooltip names the keys
// that step it.
import { ZOOM_SCALES } from '../../commands/canvas_view_specs';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { tooltip } from '../kit/tooltip';
import { type UiContext, runCommand } from './context';

export function createZoom(ui: UiContext) {
    const root = make('span', 'status-bar__zoom');
    const select = make('select', 'status-bar__zoom-select');
    select.dataset.test = 'view.zoom';
    select.setAttribute('aria-label', 'Zoom');
    const keys = (id: string) => ui.commands.present(id, ui.store.get()).shortcut;
    tooltip(select, `Zoom (${keys('view.zoom-in')}, ${keys('view.zoom-out')})`);
    const fit = make('option', '', 'Fit width');
    fit.value = 'fit';
    select.append(fit);
    const other = make('option');
    other.hidden = true;
    select.append(other);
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
        runCommand(ui, 'view.zoom', select.value === 'fit' ? 'fit' : Number(select.value));
        if (pointer) ui.events.emit('focus-page');
        pointer = false;
    });
    const width = button({
        label: 'Fit width',
        icon: 'move-horizontal',
        iconOnly: true,
        variant: 'quiet',
        test: 'view.fit-width',
        onClick: () => runCommand(ui, 'view.fit-width'),
    });
    width.addEventListener('pointerdown', (event) => event.preventDefault());
    root.append(select, width);
    const destroy = ui.store.watch(
        (s) => s.workspace,
        (w) => {
            const value = w.fitWidth ? 'fit' : String(w.zoom);
            const listed = w.fitWidth || ZOOM_SCALES.some((scale) => String(scale) === value);
            other.hidden = listed;
            if (!listed) {
                other.value = value;
                other.textContent = `${Math.round(w.zoom * 100)}%`;
            }
            if (select.value !== value) select.value = value;
            fit.textContent = `Fit width (${Math.round(w.zoom * 100)}%)`;
            width.setAttribute('aria-pressed', String(w.fitWidth));
        },
    );
    return { root, destroy };
}
