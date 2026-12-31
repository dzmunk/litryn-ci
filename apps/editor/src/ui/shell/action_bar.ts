// The context toolbar, under the menu bar: the controls for what the person works on. With text
// as the subject (a caret or a range, on the page or in Source), or nothing selected, it is the
// Text tool's toolbar (text_toolbar.ts); with an object it names the object and its page, and Float
// frees an object written in text or puts a free one back in its line. Show in Source ends it for
// either. A verb keeps the keyboard where the text is, so the selection it acts
// on stays.
import './action_bar.css';
import { loadPart } from '../../state/code_parts';
import type { Subject } from '../../state/slices';
import { selectedResolution, showResolution } from '../image_resolution';
import { make } from '../kit/dom';
import { tooltip } from '../kit/tooltip';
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

// Sibling order and transforms use the same commands as the Object menu. They are single-object
// operations. A multiple selection still has Delete and the menu's Group.
function objectTools(ui: UiContext) {
    const root = make('div', 'action-bar__objects');
    const tools = [
        { id: 'object.duplicate', icon: 'copy', test: 'object.duplicate' },
        { id: 'object-menu.front', icon: 'front', test: 'arrange.front' },
        { id: 'object-menu.forward', icon: 'forward', test: 'object.forward' },
        { id: 'object-menu.backward', icon: 'backward', test: 'object.backward' },
        { id: 'object-menu.back', icon: 'back', test: 'arrange.back' },
        { id: 'object-menu.rotate-left', icon: 'rotate-left', test: 'transform.rotate-left' },
        { id: 'object-menu.rotate-right', icon: 'rotate', test: 'transform.rotate-right' },
        { id: 'object-menu.flip-x', icon: 'flip-x', test: 'transform.flip-x' },
        { id: 'object-menu.flip-y', icon: 'flip-y', test: 'transform.flip-y' },
    ].map((verb) => ({ id: verb.id, button: verbButton(ui, verb) }));
    root.append(...tools.map((t) => t.button));
    return {
        root,
        watch() {
            return ui.store.watch(
                (s) => s.model.publishing,
                () => {
                    const subject = ui.store.get().selection.subject;
                    if (subject.kind === 'object') this.show(subject);
                },
            );
        },
        show(subject: Subject) {
            root.hidden = subject.kind !== 'object' || !subject.key;
            if (!root.hidden)
                for (const tool of tools) showVerb(ui, tool.id, tool.button, ui.store.get());
        },
    };
}

// Load only once a selection needs object fields. The component reads the current
// selection on mount, including any preview that began while its code loaded.
function geometry(ui: UiContext, before: HTMLElement) {
    const active = new Map<string, ActionBarComponent | null>();
    let disposed = false;
    const stop = ui.store.watch(
        (s) => s.selection.subject.kind,
        (kind) => {
            if ((kind !== 'object' && kind !== 'in-text') || active.has(kind)) return;
            active.set(kind, null);
            const load =
                kind === 'object'
                    ? loadPart(() => import('./page_toolbar')).then((p) => p.pageToolbar)
                    : loadPart(() => import('./in_text_toolbar')).then((p) => p.inTextToolbar);
            void load.then(
                (build) => {
                    if (disposed) return;
                    const component = build(ui);
                    active.set(kind, component);
                    before.before(component.root);
                },
                () => active.delete(kind),
            );
        },
    );
    return () => {
        disposed = true;
        stop();
        for (const component of active.values()) component?.destroy();
    };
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
    });
    const float = verbButton(ui, {
        id: 'object.float-in-text',
        icon: 'move',
        test: 'object.float',
    });
    const end = make('div', 'action-bar__end');
    const remove = verbButton(ui, { id: 'object.delete', icon: 'trash', test: 'object.delete' });
    end.append(float, remove, source);
    const objects = objectTools(ui);
    const ppi = make('span', 'image-resolution');
    ppi.dataset.test = 'selection.resolution';
    tooltip(ppi, 'Effective resolution at this size');
    showResolution(ppi, selectedResolution(ui.store.get()), true);
    root.append(subject, ppi, objects.root, text.root, end);
    const showKind = (shown: Subject) => {
        const object = shown.kind === 'object' || shown.kind === 'in-text';
        if (text.root.hidden !== object) text.root.hidden = object;
        if (subject.hidden !== !object) subject.hidden = !object;
        showVerb(ui, 'object.delete', remove, ui.store.get());
        objects.show(shown);
        showSubject(subject, shown);
    };
    const unwatch = [
        ui.store.watch(selectedResolution, (value) => showResolution(ppi, value, true)),
        ui.store.watch(
            (s) => s.selection.formats,
            () => showVerb(ui, 'selection.show-in-source', source, ui.store.get()),
        ),
        ui.store.watch((s) => s.selection.subject, showKind),
        objects.watch(),
        geometry(ui, objects.root),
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
