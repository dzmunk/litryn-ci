// A panel: a titled region with its actions, and an empty, loading or error state.
import panelCss from './panel.css?text';
import { adoptSheet } from './adopt_sheet';
import { type Hooked, flag, hooked, make, uid } from './dom';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(panelCss);

type KitPanel = HTMLElement & {
    body: HTMLElement;
    /** Nothing to show: the body is replaced by a short line. */
    setEmpty(text: string | null): void;
    setLoading(loading: boolean): void;
    setError(text: string | null): void;
};

export function panel(options: Hooked & { title: string; actions?: HTMLElement[] }): KitPanel {
    const p = hooked(make('aside', 'kit-panel'), options.test) as KitPanel;
    const id = uid('panel');
    const head = make('header', 'kit-panel__head');
    const title = make('h2', 'kit-panel__title', options.title);
    title.id = id;
    head.append(title, ...(options.actions ?? []));
    p.setAttribute('aria-labelledby', id);
    const body = make('div', 'kit-panel__body');
    const note = make('p', 'kit-panel__note');
    note.hidden = true;
    p.append(head, note, body);
    p.body = body;
    p.setEmpty = (text) => {
        note.textContent = text ?? '';
        note.hidden = !text;
        flag(note, 'error', false);
        body.hidden = !!text;
    };
    p.setError = (text) => {
        p.setEmpty(text);
        flag(note, 'error', !!text);
        if (text) note.setAttribute('role', 'alert');
        else note.removeAttribute('role');
    };
    p.setLoading = (loading) => p.toggleAttribute('aria-busy', loading);
    return p;
}
