// The context toolbar, under the menu bar: the controls for what the person works on. With text
// as the subject (a caret or a range, on the page or in Source), or nothing selected, it is the
// Text tool's toolbar (text_toolbar.ts); with an object it names the object and its page, and Float
// frees an object written in text or puts a free one back in its line. Show in Source ends it for
// either. A verb keeps the keyboard where the text is, so the selection it acts
// on stays.
import './action_bar.css';
import type { Subject } from '../../state/slices';
import { make } from '../kit/dom';
import type { UiContext } from './context';
import { createTextToolbar, showVerb, verbButton } from './text_toolbar';

interface ActionBarComponent {
    readonly root: HTMLElement;
    destroy(): void;
}

// The subject's kind in strong type, then where it is: "Text frame · page 2". Written only when
// it changes: the selection is mirrored again on every key.
function showSubject(element: HTMLElement, subject: Subject) {
    const object = subject.kind === 'object' || subject.kind === 'in-text';
    const shown = object ? `${subject.kind} ${subject.what} ${subject.page}` : subject.kind;
    if (element.dataset.shown === shown) return;
    element.dataset.shown = shown;
    if (object)
        element.replaceChildren(
            make('strong', 'action-bar__kind', subject.what),
            subject.page ? ` · page ${subject.page}` : '',
        );
    else
        element.replaceChildren(
            subject.kind === 'text' ? make('strong', 'action-bar__kind', 'Text') : '',
        );
}

export function createActionBar(ui: UiContext): ActionBarComponent {
    const root = make('div', 'action-bar');
    root.setAttribute('role', 'toolbar');
    root.setAttribute('aria-label', 'Controls for the selection');
    const subject = make('div', 'action-bar__subject');
    subject.dataset.test = 'selection.subject';
    const text = createTextToolbar(ui);
    const source = verbButton(ui, {
        id: 'selection.show-in-source',
        icon: 'source',
        test: 'selection.show-in-source',
        keepsFocus: true,
    });
    const float = verbButton(ui, {
        id: 'object.float-in-text',
        icon: 'move',
        test: 'object.float',
    });
    const end = make('div', 'action-bar__end');
    const remove = verbButton(ui, { id: 'object.delete', icon: 'trash', test: 'object.delete' });
    end.append(float, remove, source);
    root.append(subject, text.root, end);
    const showKind = (shown: Subject) => {
        const object = shown.kind === 'object' || shown.kind === 'in-text';
        if (text.root.hidden !== object) text.root.hidden = object;
        if (subject.hidden !== !object) subject.hidden = !object;
        showVerb(ui, 'object.delete', remove, ui.store.get());
        showSubject(subject, shown);
    };
    const unwatch = [
        ui.store.watch(
            (s) => s.selection.formats,
            () => showVerb(ui, 'selection.show-in-source', source, ui.store.get()),
        ),
        ui.store.watch((s) => s.selection.subject, showKind),
        // Float follows the subject and the objects read for it.
        ui.store.watch(
            (s) => [s.selection.subject, s.model.textObjects] as const,
            () => showVerb(ui, 'object.float-in-text', float, ui.store.get()),
            (a, b) => a[0] === b[0] && a[1] === b[1],
        ),
    ];
    showKind(ui.store.get().selection.subject);
    showVerb(ui, 'object.float-in-text', float, ui.store.get());
    return {
        root,
        destroy: () => {
            text.destroy();
            unwatch.forEach((stop) => stop());
        },
    };
}
