// The source pane's completion list (Ctrl+Space): the commands, options and values the
// document declares, offered at the caret. It reads only the native schema query, which never
// executes setup, so it is available before trust. A stale list is harmless: it inserts through
// the same transaction path as typing and the native parser remains the authority.
import css from './completion.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { saysWhole, tooltip } from '../kit/tooltip';
import { Prec, StateEffect, StateField } from '@codemirror/state';
import { type EditorView, keymap, showTooltip, type Tooltip } from '@codemirror/view';
import { type Completion, completeAt, retainedSelection } from '../../edits/completion';

import { createSchema } from './completion_schema';
import type { CompletionHost } from './completion_loader';

adoptSheet(css);

type Listed = Completion & { selected: number };
const setList = StateEffect.define<Completion | null>();
const moveList = StateEffect.define<number>();

function nextList(
    value: Listed | null,
    transaction: {
        docChanged: boolean;
        selection?: unknown;
        effects: readonly StateEffect<unknown>[];
    },
) {
    if (transaction.docChanged || transaction.selection) value = null;
    for (const effect of transaction.effects) {
        if (effect.is(setList))
            value = effect.value && {
                ...effect.value,
                selected: retainedSelection(value, effect.value),
            };
        if (effect.is(moveList) && value)
            value = {
                ...value,
                selected:
                    (value.selected + effect.value + value.options.length) % value.options.length,
            };
    }
    return value;
}

function listTooltip(value: Listed, accept: (view: EditorView, index: number) => void): Tooltip {
    return {
        pos: value.from,
        above: false,
        strictSide: false,
        arrow: false,
        create: (view) => {
            const dom = document.createElement('ul');
            dom.className = 'completion';
            dom.dataset.test = 'completion.list';
            dom.setAttribute('role', 'listbox');
            dom.setAttribute('aria-label', 'Declared commands');
            value.options.forEach((option, i) => {
                const item = document.createElement('li');
                item.className = 'completion__option';
                item.setAttribute('role', 'option');
                item.setAttribute('aria-selected', String(i === value.selected));
                tooltip(item, option.info);
                const label = document.createElement('b');
                label.textContent = option.label;
                const detail = document.createElement('span');
                detail.className = 'completion__detail';
                detail.textContent = option.detail;
                saysWhole(detail);
                item.append(label, detail);
                item.addEventListener('mousedown', (event) => {
                    event.preventDefault();
                    accept(view, i);
                });
                dom.append(item);
            });
            return { dom };
        },
    };
}

function accept(view: EditorView, field: StateField<Listed | null>, index?: number) {
    const value = view.state.field(field);
    if (!value) return false;
    const option = value.options[index ?? value.selected]!;
    view.dispatch({
        changes: { from: value.from, to: value.to, insert: option.insert },
        selection: { anchor: value.from + option.insert.length },
        userEvent: 'input.complete',
        effects: setList.of(null),
    });
    return true;
}

function listKeys(
    field: StateField<Listed | null>,
    open: (view: EditorView) => boolean,
    schema: ReturnType<typeof createSchema>,
) {
    const move = (step: number) => (view: EditorView) => {
        if (!view.state.field(field)) return false;
        view.dispatch({ effects: moveList.of(step) });
        return true;
    };
    return Prec.highest(
        keymap.of([
            { key: 'Ctrl-Space', run: (view) => (schema.refresh(), open(view)) },
            { key: 'ArrowDown', run: move(1) },
            { key: 'ArrowUp', run: move(-1) },
            { key: 'Enter', run: (view) => accept(view, field) },
            { key: 'Tab', run: (view) => accept(view, field) },
            {
                key: 'Escape',
                run: (view) => {
                    schema.dismiss();
                    if (!view.state.field(field)) return false;
                    view.dispatch({ effects: setList.of(null) });
                    return true;
                },
            },
        ]),
    );
}

export function createCompletion(host: CompletionHost) {
    const field: StateField<Listed | null> = StateField.define<Listed | null>({
        create: () => null,
        update: nextList,
        provide: (self) =>
            showTooltip.computeN([self], (state) => {
                const value = state.field(self);
                return value ? [listTooltip(value, (view, i) => accept(view, self, i))] : [];
            }),
    });
    function open(view: EditorView) {
        if (host.composing()) return false;
        const selection = view.state.selection.main;
        const found = selection.empty
            ? completeAt(view.state.doc.toString(), selection.head, schema.schema)
            : null;
        if (found || view.state.field(field)) view.dispatch({ effects: setList.of(found) });
        return found !== null;
    }
    const schema = createSchema(host, () => {
        const view = host.view();
        if (view?.hasFocus) open(view);
    });
    return {
        extensions: [field, listKeys(field, open, schema)],
        dismiss: schema.dismiss,
        request(view: EditorView) {
            schema.refresh();
            open(view);
        },
        /** Typing a command, option or value offers the declared list. */
        typed(refresh: boolean) {
            if (host.composing()) return;
            if (refresh) schema.refresh();
            queueMicrotask(() => {
                const view = host.view();
                if (view?.hasFocus) open(view);
            });
        },
    };
}
