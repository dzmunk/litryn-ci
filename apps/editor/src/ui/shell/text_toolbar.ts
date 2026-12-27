// The Text tool's context toolbar (the workspace design's §4): the paragraph's style; its font,
// weight and size; the character formats; its colour; its alignment and leading; lists; links,
// notes, references and inserts; then character style, tracking, capitals, the spaces round the
// paragraph and hyphenation, under » More controls when the window is too narrow for them. Each control is the Properties field or the menu command of the
// same name: a field (text_fields.ts) writes on the caret's paragraph and shows the value in
// force; a format verb runs its command and is pressed while the format is in force. A control
// whose command does not exist yet is disabled with the reason. Values are read from the
// paragraph reading, which is read again only once typing rests: typing does no work here. Every
// choice made in it gives the keyboard back to the text before its command runs, made with the
// keys as with the mouse, so what is typed straight after it follows it (text_fields.ts).
import './text_toolbar.css';
import type { TextFacts } from '../properties/paragraph_facts';
import { insertVerbItems } from '../../commands/menus';
import { loadPart } from '../../state/code_parts';
import type { EditorState } from '../../state/slices';
import { button, type KitButton } from '../kit/button';
import { RETURN_KEYBOARD, make } from '../kit/dom';
import { menuButton } from '../kit/menu';
import { type Fields, paragraphFields, type wideFields } from './text_fields';
import { listsOf, showCharacterStyle, showFields } from './text_fields_shown';
import { type UiContext, runCommand } from './context';
import { toolbarOverflow } from './toolbar_overflow';

interface Verb {
    id: string;
    /** An icon's name, or the letter a format shows in its own form: `B`, `I`, `U`, `S`, and
     * `x^` and `x_` for superscript and subscript. */
    icon?: string;
    letter?: string;
    test?: string;
}
const FORMATS: Verb[] = [
    { id: 'format.strong', letter: 'B', test: 'format.strong' },
    { id: 'format.emphasis', letter: 'I', test: 'format.emphasis' },
    { id: 'format.underline', letter: 'U', test: 'format.underline' },
    { id: 'format.strike', letter: 'S', test: 'format.strike' },
    { id: 'format.superscript', letter: 'x^' },
    { id: 'format.subscript', letter: 'x_' },
];
/** Each letter in the form its format gives it. */
const FACES: Record<string, () => (Node | string)[]> = {
    B: () => [make('b', undefined, 'B')],
    I: () => [make('i', 'text-toolbar__italic', 'I')],
    U: () => [make('u', undefined, 'U')],
    S: () => [make('s', undefined, 'S')],
    'x^': () => ['x', make('sup', 'text-toolbar__index', '2')],
    x_: () => ['x', make('sub', 'text-toolbar__index', '2')],
};
const LISTS: Verb[] = [
    { id: 'insert.list', icon: 'bullets', test: 'toolbar.list' },
    { id: 'insert.numbered-list', icon: 'numbered', test: 'toolbar.numbered-list' },
    { id: 'list.decrease-level', icon: 'outdent', test: 'toolbar.decrease-level' },
    { id: 'list.increase-level', icon: 'indent', test: 'toolbar.increase-level' },
];
const NOTES: Verb[] = [
    { id: 'insert.link', icon: 'link', test: 'insert.link' },
    { id: 'insert.footnote', icon: 'footnote' },
    { id: 'insert.reference', icon: 'reference', test: 'insert.reference' },
];
/** A verb as an icon or a letter: its command's label is its name and its tooltip with the keys.
 * It keeps the keyboard in the text it acts on, so the selection it acts on stays; one of the
 * Text toolbar's (`text`) gives it back there when pressed with the keys too, before it runs. */
export function verbButton(ui: UiContext, verb: Verb, text = false) {
    const b = button({
        label: ui.commands.spec(verb.id)!.label.replace(/…$/, ''),
        icon: verb.icon,
        iconOnly: true,
        variant: 'quiet',
        test: verb.test,
        title: ui.commands.title(verb.id),
        onClick: () => {
            if (text) b.dispatchEvent(new Event(RETURN_KEYBOARD, { bubbles: true }));
            runCommand(ui, verb.id);
        },
    });
    b.classList.add('text-toolbar__verb');
    if (verb.letter) {
        const face = make('span', 'text-toolbar__letter');
        face.setAttribute('aria-hidden', 'true');
        face.append(...FACES[verb.letter]!());
        b.append(face);
    }
    // The keyboard stays in the text it acts on, as a word processor's ribbon leaves it; a verb
    // asking a value moves it to its dialog itself.
    b.addEventListener('pointerdown', (event) => event.preventDefault());
    return b;
}

/** A verb's state: shown or not, enabled or why not, and pressed for a format in force or Float
 * for a free object. */
export function showVerb(ui: UiContext, id: string, b: KitButton, state: EditorState) {
    const shown = ui.commands.present(id, state);
    if (b.hidden !== !!shown.hidden) b.hidden = !!shown.hidden;
    if (b.disabled !== !!shown.disabled) b.disabled = !!shown.disabled;
    const tip = shown.disabled || ui.commands.title(id);
    if (b.dataset.tooltip !== tip) b.dataset.tooltip = tip;
    const pressed = shown.checked === undefined ? null : String(shown.checked);
    if (b.getAttribute('aria-pressed') !== pressed) {
        if (pressed === null) b.removeAttribute('aria-pressed');
        else b.setAttribute('aria-pressed', pressed);
    }
}

const group = (...parts: HTMLElement[]) => {
    const g = make('div', 'text-toolbar__group');
    g.append(...parts);
    return g;
};
const rule = () => {
    const r = make('span', 'text-toolbar__rule');
    r.dataset.rule = '';
    return r;
};

function insertMenu(ui: UiContext) {
    const menu = menuButton({
        label: 'Insert',
        icon: 'insert',
        iconOnly: true,
        variant: 'quiet',
        test: 'toolbar.insert',
        items: insertVerbItems.map((id) =>
            id === '-'
                ? 'separator'
                : {
                      label: ui.commands.spec(id)!.label,
                      shortcut: ui.commands.present(id, ui.store.get()).shortcut,
                      returns: true,
                      onSelect: () => runCommand(ui, id),
                  },
        ),
    });
    menu.classList.add('text-toolbar__menu');
    return menu;
}

/** The controls in the design's order: style; font, weight, size; formats and colours;
 * alignment and leading; lists and levels; links, notes, references and Insert. */
function layout(ui: UiContext, c: Fields, button: (id: string) => HTMLElement) {
    const root = make('div', 'text-toolbar');
    root.append(
        group(c.style),
        rule(),
        group(c.font, c.weight, c.size.element),
        rule(),
        group(...FORMATS.map((v) => button(v.id))),
        group(c.colour),
        rule(),
        group(...c.aligns.map(([, b]) => b), c.more),
        group(c.leading.element),
        rule(),
        group(...LISTS.map((v) => button(v.id))),
        rule(),
        group(...NOTES.map((v) => button(v.id)), insertMenu(ui)),
        wideGroup(c.wide),
    );
    return root;
}

/** Last in the row: where the window is too narrow they are under » More controls, as every
 * group that does not fit is (toolbar_overflow.ts). */
function wideGroup(w: ReturnType<typeof wideFields>) {
    const g = group(
        rule(),
        w.characterStyle,
        w.tracking.element,
        w.caps,
        w.before.element,
        w.after.element,
        rule(),
        w.hyphenate,
    );
    g.classList.add('text-toolbar__wide');
    return g;
}

export function createTextToolbar(ui: UiContext) {
    let documentId = '';
    const fields = paragraphFields(
        ui,
        () => documentId,
        () => show(),
    );
    const c = fields.controls;
    const verbs = [...FORMATS, ...LISTS, ...NOTES].map(
        (verb) => [verb, verbButton(ui, verb, true)] as const,
    );
    // What does not fit the window moves into the » panel.
    const { root, destroy } = toolbarOverflow(
        layout(ui, c, (id) => verbs.find(([v]) => v.id === id)![1]),
        { test: 'toolbar.more' },
    );
    let facts: ((s: EditorState, typed: boolean) => TextFacts) | null = null;
    const show = () => {
        const state = ui.store.get();
        documentId = state.session.document ?? '';
        fields.lists(listsOf(state));
        showFields(c, facts ? facts(state, true) : null, state);
    };
    // The facts' module loads with the first reading.
    const read = () => {
        if (facts || !ui.store.get().model.paragraph) return show();
        void loadPart(() => import('../properties/paragraph_facts')).then((m) => {
            facts = m.textFacts;
            show();
        });
    };
    const unwatch = [
        ui.store.watch(
            (s) => [s.model.paragraph, s.model.publishing, s.selection.subject.kind] as const,
            read,
            (a, b) => a.every((part, k) => part === b[k]),
        ),
        ui.store.watch(
            (s) => s.selection.formats,
            () => {
                const state = ui.store.get();
                for (const [verb, b] of verbs) showVerb(ui, verb.id, b, state);
                // Character style acts on a selected range, which the formats' reading names.
                showCharacterStyle(c, state);
            },
        ),
    ];
    unwatch.push(destroy);
    read();
    return { root, destroy: () => unwatch.forEach((stop) => stop()) };
}
