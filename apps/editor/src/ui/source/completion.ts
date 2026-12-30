// The source pane's completion list and its note on the name under the pointer (EDITOR_APP "Source
// completion"): what can be written at the caret, and what a command, an option or a declared name
// is. Both are asked of the language service about the session's own text, which it reads without
// running anything, so they are there before trust. A letter typed only narrows the list; what is
// taken goes in through the same transactions as typing, and the native parser stays the judge.
import css from './completion.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import {
    ChangeSet,
    type EditorState,
    Facet,
    Prec,
    StateEffect,
    StateField,
    type Text,
    type Transaction,
} from '@codemirror/state';
import { EditorView, hoverTooltip, keymap, showTooltip, type TooltipView } from '@codemirror/view';
import { make, setAttribute, setHidden, uid } from '../kit/dom';
import { saysWhole } from '../kit/tooltip';
import type { CompletionHost } from './completion_loader';
import { fitting, noteIn, type Offer, type Offers, offersIn } from './offers';
import { said } from './said';

adoptSheet(css);

/** What can be written at the caret, what of it fits the word there, and which of that is chosen,
 * -1 for none: nothing is until a letter is typed, or the person asks for the list or moves in it
 * (`held`), so that Enter and Tab after a comma are the text's. */
type Listed = Offers & { readonly fit: readonly Offer[]; chosen: number; held: boolean };
const setList = StateEffect.define<Listed | null>();
const choose = StateEffect.define<number>();

/** The list for the word up to `head`, with `was` still chosen where the person chose it; null once
 * the caret has left the word. A word that is all there is to write leaves nothing to offer, unless
 * the person asked at it (`whole`), who reads what it is. */
function listed(
    { from, to, offers }: Offers,
    text: Text,
    head: number,
    held: boolean,
    { was, whole = false }: { was?: Offer; whole?: boolean } = {},
): Listed | null {
    if (head < from || head > to) return null;
    // Space typed before an option or a value is not of it; after a backslash it ends the command.
    const typed = text.sliceString(from, head),
        word = text.sliceString(from - 1, from) === '\\' ? typed : typed.trimStart(),
        fit = fitting(offers, word);
    if (!fit.length && /\s/.test(word)) return null;
    const written = !whole && fit.length === 1 && fit[0]!.text === word;
    const chosen = held || word ? Math.max(0, held && was ? fit.indexOf(was) : 0) : -1;
    return { from: head - word.length, to, offers, fit: written ? [] : fit, chosen, held };
}

/** The list after an edit or a move of the caret. */
function followed(value: Listed, transaction: Transaction) {
    const { changes, docChanged, newDoc, newSelection, startState } = transaction;
    if (!docChanged) return newSelection.eq(startState.selection) ? value : null;
    let gone = transaction.isUserEvent('input.complete');
    changes.iterChangedRanges((from) => void (gone ||= from < value.from));
    const { empty, head } = newSelection.main;
    if (gone || !empty) return null;
    const to = changes.mapPos(value.to, 1);
    return listed({ ...value, to }, newDoc, head, value.held, { was: value.fit[value.chosen] });
}

const field = StateField.define<Listed | null>({
    create: () => null,
    update(value, transaction) {
        value &&= followed(value, transaction);
        for (const effect of transaction.effects) {
            if (effect.is(setList)) value = effect.value;
            if (effect.is(choose) && value) value = { ...value, chosen: effect.value, held: true };
        }
        return value;
    },
    provide: (self) => [
        showTooltip.compute([self], (state) => {
            const value = state.field(self);
            return value?.fit.length
                ? { pos: value.from, above: false, strictSide: false, arrow: false, create: draws }
                : null;
        }),
        // The keyboard stays in the text, which says which option is chosen.
        EditorView.contentAttributes.compute([self], (state): Record<string, string> => {
            const { fit, chosen } = state.field(self) ?? { fit: [], chosen: -1 };
            return {
                ...(fit.length ? { 'aria-controls': LIST } : {}),
                ...(fit[chosen] ? { 'aria-activedescendant': `${LIST}-${chosen}` } : {}),
            };
        }),
    ],
});

const LIST = uid('completion');
/** Writes the option at an index of the list, as a press on it does. */
const takes = Facet.define<(view: EditorView, index: number) => boolean>();

function option({ label, aside }: Offer, i: number) {
    const item = make('li', 'completion__option');
    item.id = `${LIST}-${i}`;
    item.setAttribute('role', 'option');
    const beside = make('span', 'completion__aside', aside);
    saysWhole(beside);
    item.append(make('b', undefined, label), beside);
    return item;
}

/** The one list, drawn anew when what fits changes and else only marked. */
function draws(view: EditorView): TooltipView {
    const dom = make('div'),
        box = make('div', 'completion'),
        list = make('ul', 'completion__list'),
        about = make('div', 'completion__about');
    list.id = LIST;
    list.dataset.test = 'completion.list';
    list.setAttribute('role', 'listbox');
    list.setAttribute('aria-label', 'What can be written here');
    about.dataset.test = 'completion.about';
    box.append(list, about);
    dom.append(box);
    // The text keeps the keyboard.
    dom.addEventListener('mousedown', (event) => {
        event.preventDefault();
        const item = (event.target as Element).closest('li');
        if (item) view.state.facet(takes)[0]!(view, [...list.children].indexOf(item));
    });
    let shown: Listed | null = null;
    function draw(value: Listed) {
        if (value.fit !== shown?.fit) list.replaceChildren(...value.fit.map(option));
        [...list.children].forEach((item, i) =>
            setAttribute(item, 'aria-selected', String(i === value.chosen)),
        );
        const { means = '', says = '' } = value.fit[value.chosen] ?? {};
        setHidden(about, !means && !says);
        about.replaceChildren(...said(`${means}\n\n${says}`));
        about.scrollTop = 0;
        shown = value;
    }
    /** Scrolls the list to the option chosen. */
    function reach() {
        const item = list.children[shown!.chosen] as HTMLElement | undefined;
        if (!item) return void (list.scrollTop = 0);
        const { offsetTop: top, offsetHeight: height } = item;
        if (top < list.scrollTop) list.scrollTop = top;
        else if (top + height > list.scrollTop + list.clientHeight)
            list.scrollTop = top + height - list.clientHeight;
    }
    draw(view.state.field(field)!);
    return {
        dom,
        mount: reach,
        update({ state }) {
            const value = state.field(field);
            if (!value || value === shown) return;
            draw(value);
            reach();
        },
    };
}

/** The list's keys, its own only while it is open; with none chosen Enter and Tab are the text's. */
function keys(ask: (state: EditorState, held: boolean) => void, leave: () => void) {
    /** Down from the last is the first, and up from the first the last; a page ends at either. */
    const move = (by: number, page = false) => ({
        run(view: EditorView) {
            const { fit, chosen } = view.state.field(field) ?? { fit: [], chosen: -1 };
            if (!fit.length) return false;
            const next = (chosen < 0 && by < 0 ? fit.length : chosen) + by;
            const at = page
                ? Math.max(0, Math.min(fit.length - 1, next))
                : (next + fit.length) % fit.length;
            view.dispatch({ effects: choose.of(at) });
            return true;
        },
    });
    const take = (view: EditorView) => {
        const { fit, chosen } = view.state.field(field) ?? { fit: [], chosen: -1 };
        return !!fit[chosen] && view.state.facet(takes)[0]!(view, chosen);
    };
    return Prec.highest(
        keymap.of([
            { key: 'Ctrl-Space', run: ({ state }) => (ask(state, true), true) },
            { key: 'ArrowDown', ...move(1) },
            { key: 'ArrowUp', ...move(-1) },
            { key: 'PageDown', ...move(8, true) },
            { key: 'PageUp', ...move(-8, true) },
            { key: 'Enter', run: take },
            { key: 'Tab', run: take },
            {
                key: 'Escape',
                run(view) {
                    leave();
                    if (!view.state.field(field)?.fit.length) return false;
                    view.dispatch({ effects: setList.of(null) });
                    return true;
                },
            },
        ]),
    );
}

/** Writes the option at `index` in place of the word at the caret, as typing is; says what. */
function write(view: EditorView, index: number) {
    const { from, to, fit } = view.state.field(field)!,
        { text } = fit[index]!;
    view.dispatch({
        changes: { from, to, insert: text },
        selection: { anchor: from + text.length },
        userEvent: 'input.complete',
        scrollIntoView: true,
    });
    return text;
}

/** The note on the name under the pointer. */
const notes = (told: CompletionHost['ask']) =>
    hoverTooltip(
        async (_, pos) => {
            const note = noteIn(await told('hover', () => pos));
            if (!note) return null;
            const create = () => {
                const dom = make('div', 'completion__note');
                dom.dataset.test = 'completion.note';
                dom.append(...said(note.says));
                return { dom };
            };
            return { pos: note.from, end: note.to, above: true, create };
        },
        { hideOnChange: true },
    );

/** The list and the note have frames of their own. */
const unframed = EditorView.theme({ '.cm-tooltip': { border: 0, background: 'none' } });

export function createCompletion(host: CompletionHost) {
    // Not told where the service cannot be asked: a composition runs, or the connection is lost.
    const told: CompletionHost['ask'] = (method, at) => host.ask(method, at).catch(() => null);
    /** The question the list waits for: where the caret stood in the text as it was, and the changes
     * to that text since. It is sent once what was typed is answered, from the caret as it then is. */
    let asked: { at: number; since: ChangeSet } | null = null;

    async function ask({ doc, selection }: EditorState, held: boolean) {
        if (host.composing() || !selection.main.empty) return;
        const question = (asked = { at: selection.main.head, since: ChangeSet.empty(doc.length) });
        const answer = await told('completion', () => {
            const { state } = host.view()!,
                { head } = state.selection.main;
            // The person went elsewhere, or asked again.
            if (question !== asked || question.since.mapPos(question.at, 1) !== head) return null;
            question.since = ChangeSet.empty(state.doc.length);
            return head;
        });
        const view = host.view();
        if (question !== asked || !view) return;
        asked = null;
        const offers = offersIn(answer),
            { empty, head } = view.state.selection.main;
        let list: Listed | null = null;
        if (offers && empty && view.hasFocus) {
            const { since } = question,
                from = since.mapPos(offers.from, -1),
                to = since.mapPos(offers.to, 1);
            list = listed({ ...offers, from, to }, view.state.doc, head, held, { whole: held });
        }
        if (list || view.state.field(field)) view.dispatch({ effects: setList.of(list) });
    }

    /** An option's name is followed by its value, and a folder's by what is in it. */
    function take(view: EditorView, index: number) {
        if (/[:/]\s*$/.test(write(view, index))) void ask(view.state, false);
        return true;
    }

    const leave = () => void (asked = null);
    return {
        extensions: [
            field,
            takes.of(take),
            keys((state, held) => void ask(state, held), leave),
            EditorView.updateListener.of(({ changes, docChanged }) => {
                if (asked && docChanged) asked.since = asked.since.compose(changes);
            }),
            EditorView.focusChangeEffect.of((_, focusing) => (focusing ? null : setList.of(null))),
            notes(told),
            unframed,
        ],
        /** Asks for what can be written at the caret of `state`, the view's; `held` when the person
         * asked for the list. */
        ask: (state: EditorState, held: boolean) => void ask(state, held),
        /** Another document takes the place of this one: a late answer is not of it. */
        leave,
    };
}
