import type { SourceService } from '../core/source';
import type { Ui } from '../ui';

/** Opens Source with [from, to) selected in the middle of its view, and the keyboard there; while
 * a character is being composed the shell says why not. */
export function revealSource(
    ui: Pick<Ui, 'showSource'>,
    source: Pick<SourceService, 'composing' | 'show' | 'focus'>,
    from: number,
    to: number,
) {
    ui.showSource(true, 'source');
    if (source.composing) return;
    source.show(from, to);
    source.focus();
}
