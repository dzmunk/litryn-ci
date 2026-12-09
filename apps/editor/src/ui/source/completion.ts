// The source pane's completion list (Ctrl+Space): the commands, options and values the
// document declares, offered at the caret. It reads only the native schema query, which never
// executes setup, so it is available before trust. A stale list is harmless: it inserts through
// the same transaction path as typing and the native parser remains the authority.
import './completion.css';
import { Prec, StateEffect, StateField, type EditorState } from '@codemirror/state';
import { type EditorView, keymap, showTooltip, type Tooltip } from '@codemirror/view';
import {
    type CommandSchema,
    type Completion,
    completeAt,
    emptySchema,
    parseCommandSchema,
    retainedSelection,
} from '../../edits/completion';

/** What the list needs from the session: the view, whether a composition is running, the
 * identity a schema belongs to (document, revision and libraries), and the schema query. */
interface CompletionHost {
    view(): EditorView | null;
    composing(): boolean;
    identity(): string | null;
    query(): Promise<{ commandSchema?: string | null }>;
}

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
                item.title = option.info;
                const label = document.createElement('b');
                label.textContent = option.label;
                const detail = document.createElement('span');
                detail.className = 'completion__detail';
                detail.textContent = option.detail;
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

// The schema of the current identity. The query waits for idle source; while input is pending
// it retries shortly, and a reply reopens the list only if the caret still has something to
// offer and the list was not dismissed meanwhile. Only the person's typing or Ctrl+Space asks to
// reopen; a retry keeps a dismissal.
function createSchema(host: CompletionHost, reopen: () => void) {
    const state = { schema: emptySchema as CommandSchema, identity: '', wanted: false };
    let retry = 0;
    let reopens = false;
    function request() {
        const identity = host.identity();
        if (!identity || identity === state.identity) return;
        state.wanted = true;
        if (retry) return;
        retry = window.setTimeout(() => {
            retry = 0;
            const asked = host.identity();
            if (!asked) return;
            void host
                .query()
                .then((reply) => {
                    if (!reply.commandSchema) throw Error('Source moved on');
                    state.schema = parseCommandSchema(reply.commandSchema);
                    state.identity = asked;
                    state.wanted = false;
                    if (reopens && host.view()?.hasFocus) reopen();
                })
                .catch(() => {
                    if (state.wanted) request();
                });
        }, 60);
    }
    return {
        get schema() {
            return state.schema;
        },
        refresh() {
            reopens = true;
            request();
        },
        dismiss: () => (reopens = false),
    };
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
                    if (!view.state.field(field)) return false;
                    schema.dismiss();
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
        if (view) open(view);
    });
    return {
        extensions: [field, listKeys(field, open, schema)],
        /** Typing a command, option or value offers the declared list. */
        typed(state: EditorState) {
            if (host.composing()) return;
            const head = state.selection.main.head;
            if (/[\\(,:"]/.test(state.sliceDoc(Math.max(0, head - 1), head))) schema.refresh();
            queueMicrotask(() => {
                const view = host.view();
                if (view?.hasFocus) open(view);
            });
        },
    };
}
