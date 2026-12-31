// The source pane: its header names the document and offers Show on Page; below it,
// the host the session's source editor renders into. The toggle in the menu bar opens it.
import './source_pane.css';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { saysWhole } from '../kit/tooltip';
import { type UiContext, runCommand } from '../shell/context';

export function createSourcePane(ui: UiContext) {
    const root = make('section', 'source-pane');
    root.id = 'source-pane';
    root.dataset.test = 'source.pane';
    root.setAttribute('aria-label', 'Litryn source');
    const header = make('div', 'source-pane__header');
    const name = make('span', 'source-pane__name');
    saysWhole(name);
    const show = button({
        label: 'Show on Page',
        variant: 'quiet',
        test: 'selection.reveal-document',
        title: ui.commands.title('selection.show-on-page'),
        onClick: () => runCommand(ui, 'selection.show-on-page'),
    });
    // The source selection it acts on keeps focus.
    show.addEventListener('pointerdown', (event) => event.preventDefault());
    header.append(name, show);
    const host = make('div', 'source-pane__editor');
    host.id = 'source-editor';
    host.dataset.test = 'source.editor';
    root.append(header, host);
    const destroy = ui.store.watch(
        (s) => s.session.name,
        (value) => (name.textContent = value || 'Source'),
    );
    return { root, host, destroy };
}
