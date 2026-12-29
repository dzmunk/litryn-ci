// Source's long lines wrapped (View › Wrap Lines in Source): a paragraph is one line of Source, so
// its words go on over as many rows as they need, each row as far in as the line's own text begins.
// The line numbers count lines, never rows. Home and End go to the ends of the caret's row and, there
// already, of its line (CodeMirror's `cursorLineBoundary`), as the browsers move in wrapped text.
import {
    Compartment,
    countColumn,
    type EditorState as SourceState,
    type Extension,
    RangeSet,
} from '@codemirror/state';
import { Decoration, type DecorationSet, EditorView, ViewPlugin } from '@codemirror/view';
import type { EditorState } from '../../state/slices';
import { onChange, type Store } from '../../state/store';
import { sourceWraps } from '../../state/workspace_state';

/** Rows stand no further in than this many columns, so that deeply nested text keeps its room. */
const DEEPEST = 24;

const indents = new Map<number, Decoration>();
/** The line whose first text stands `columns` in: its other rows begin there. */
function indented(columns: number) {
    const made =
        indents.get(columns) ??
        Decoration.line({
            attributes: {
                style: `padding-left: calc(${columns}ch + 6px); text-indent: -${columns}ch`,
            },
        });
    indents.set(columns, made);
    return made;
}

function rowsOf(state: SourceState, { from, to }: { from: number; to: number }): DecorationSet {
    const found = [];
    for (let at = from; at <= to; ) {
        const line = state.doc.lineAt(at);
        const space = /^[ \t]*/.exec(line.text.slice(0, DEEPEST))![0];
        let columns = Math.min(countColumn(space, state.tabSize), DEEPEST);
        // The browser counts tab stops from where the rows begin: they begin at one.
        if (space.includes('\t')) columns -= columns % state.tabSize;
        if (columns) found.push(indented(columns).range(line.from));
        at = line.to + 1;
    }
    return RangeSet.of(found);
}

const hanging = ViewPlugin.define(
    (view) => ({
        rows: rowsOf(view.state, view.viewport),
        update(update) {
            if (update.docChanged || update.viewportChanged)
                this.rows = rowsOf(update.state, update.view.viewport);
        },
    }),
    { decorations: (plugin) => plugin.rows },
);

const wrapped: Extension = [EditorView.lineWrapping, hanging];

/** Wraps the lines of `view` where the workspace in use says so, from the choice on. */
export function sourceWrapping(store: Store<EditorState>, view: () => EditorView | null) {
    const slot = new Compartment();
    const chosen = () => (sourceWraps(store.get().workspace) ? wrapped : []);
    onChange(
        store,
        (s) => sourceWraps(s.workspace),
        // It is no edit and no move: nothing the session holds back holds it back.
        () => view()?.dispatch({ effects: slot.reconfigure(chosen()), filter: false }),
    );
    return {
        get extension() {
            return slot.of(chosen());
        },
    };
}
