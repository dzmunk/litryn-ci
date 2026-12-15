// The action bar: the selection's subject, then the verbs for it. It holds verbs only,
// never a value or a field: the text verbs (formats, Link, Reference, Footnote, Insert ▾, Find),
// Float for an object written in text, and Show in Source. A format verb, and Show in Source, keep focus where the text is, so the
// selection they act on stays.
import './action_bar.css';
import { insertVerbItems } from '../../commands/menus';
import { button, type KitButton } from '../kit/button';
import { make } from '../kit/dom';
import { menuButton } from '../kit/menu';
import type { Subject } from '../../state/slices';
import { type UiContext, runCommand } from './context';

interface ActionBarComponent {
    readonly root: HTMLElement;
    destroy(): void;
}

interface Verb {
    id: string;
    icon: string;
    /** Shows only its icon; the label is its name and tooltip. */
    iconOnly?: boolean;
    /** Keeps focus in the text it acts on. */
    keepsFocus?: boolean;
    test?: string;
}

const FORMATS: Verb[] = [
    { id: 'format.strong', icon: 'bold', iconOnly: true, keepsFocus: true, test: 'format.strong' },
    {
        id: 'format.emphasis',
        icon: 'italic',
        iconOnly: true,
        keepsFocus: true,
        test: 'format.emphasis',
    },
    {
        id: 'format.underline',
        icon: 'underline',
        iconOnly: true,
        keepsFocus: true,
        test: 'format.underline',
    },
    {
        id: 'format.strike',
        icon: 'strikethrough',
        iconOnly: true,
        keepsFocus: true,
        test: 'format.strike',
    },
    { id: 'format.superscript', icon: 'superscript', iconOnly: true, keepsFocus: true },
    { id: 'format.subscript', icon: 'subscript', iconOnly: true, keepsFocus: true },
];
const REFERENCES: Verb[] = [
    { id: 'insert.link', icon: 'link', test: 'insert.link' },
    { id: 'insert.reference', icon: 'at-sign', test: 'insert.reference' },
    { id: 'insert.footnote', icon: 'asterisk' },
];

function verbButton(ui: UiContext, verb: Verb) {
    const label = ui.commands.spec(verb.id)!.label.replace(/…$/, '');
    const b = button({
        label,
        icon: verb.icon,
        iconOnly: !!verb.iconOnly,
        variant: 'quiet',
        test: verb.test,
        title: ui.commands.title(verb.id),
        onClick: () => runCommand(ui, verb.id),
    });
    b.classList.add('action-bar__verb');
    if (verb.keepsFocus) b.addEventListener('pointerdown', (event) => event.preventDefault());
    return b;
}

// A verb's state: shown or not, enabled or why not (its tooltip), and pressed for a format in
// force or Float for a free object.
function showVerb(ui: UiContext, verb: Verb, b: KitButton) {
    const shown = ui.commands.present(verb.id, ui.store.get());
    if (b.hidden !== shown.hidden) b.hidden = shown.hidden;
    if (b.disabled !== !!shown.disabled) b.disabled = !!shown.disabled;
    const tip = shown.disabled || ui.commands.title(verb.id);
    if (b.dataset.tooltip !== tip) b.dataset.tooltip = tip;
    const pressed = shown.checked === undefined ? null : String(shown.checked);
    if (b.getAttribute('aria-pressed') !== pressed) {
        if (pressed === null) b.removeAttribute('aria-pressed');
        else b.setAttribute('aria-pressed', pressed);
    }
}

function insertMenu(ui: UiContext) {
    const menu = menuButton({
        label: 'Insert',
        icon: 'plus',
        variant: 'quiet',
        items: insertVerbItems.map((id) =>
            id === '-'
                ? 'separator'
                : {
                      label: ui.commands.spec(id)!.label,
                      shortcut: ui.commands.present(id, ui.store.get()).shortcut,
                      onSelect: () => runCommand(ui, id),
                  },
        ),
    });
    menu.classList.add('action-bar__menu');
    return menu;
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
            ` · page ${subject.page}`,
        );
    else
        element.replaceChildren(
            subject.kind === 'text' ? make('strong', 'action-bar__kind', 'Text') : '',
        );
}

export function createActionBar(ui: UiContext): ActionBarComponent {
    const root = make('div', 'action-bar');
    root.setAttribute('role', 'toolbar');
    root.setAttribute('aria-label', 'Actions for the selection');
    const subject = make('div', 'action-bar__subject');
    subject.dataset.test = 'selection.subject';
    const group = (verbs: Verb[]) => {
        const g = make('div', 'action-bar__group');
        const buttons = verbs.map((verb) => [verb, verbButton(ui, verb)] as const);
        g.append(...buttons.map(([, b]) => b));
        return { g, buttons };
    };
    const formats = group(FORMATS),
        references = group(REFERENCES),
        objects = group([{ id: 'object.float-in-text', icon: 'move', test: 'object.float' }]),
        tools = group([
            { id: 'edit.find', icon: 'search', iconOnly: true },
            {
                id: 'selection.show-in-source',
                icon: 'code-xml',
                iconOnly: true,
                keepsFocus: true,
                test: 'selection.show-in-source',
            },
        ]);
    tools.g.prepend(insertMenu(ui));
    root.append(subject, formats.g, references.g, objects.g, tools.g);
    const verbs = [...formats.buttons, ...references.buttons, ...tools.buttons];
    const unwatch = [
        ui.store.watch(
            (s) => s.selection.formats,
            () => {
                for (const [verb, b] of verbs) showVerb(ui, verb, b);
            },
        ),
        // Float follows the subject and the objects read for it.
        ui.store.watch(
            (s) => [s.selection.subject, s.model.textObjects] as const,
            () => {
                for (const [verb, b] of objects.buttons) showVerb(ui, verb, b);
                objects.g.hidden = objects.buttons.every(([, b]) => b.hidden);
            },
            (a, b) => a[0] === b[0] && a[1] === b[1],
        ),
        ui.store.watch(
            (s) => s.selection.subject,
            (shown) => showSubject(subject, shown),
        ),
    ];
    return { root, destroy: () => unwatch.forEach((stop) => stop()) };
}
