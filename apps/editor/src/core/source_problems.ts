// The worker's problems marked in the source: a range is underlined, an empty one marks its line,
// each titled with its problem's text and the note the worker sends with it (for a value in error,
// what its option takes). An edit clears the marks until the next acknowledgement.
import { StateEffect, StateField, type EditorState } from '@codemirror/state';
import { Decoration, EditorView } from '@codemirror/view';
import type { Problem } from '../protocol';
import { problemName } from './problem_names';

/** Replaces the marks with the problems of the acknowledged source. */
export const problemUpdate = StateEffect.define<Problem[]>();

const isWarning = (p: Problem) => p.code >= 4000;

function mark(p: Problem, state: EditorState) {
    const title = p.note ? `${problemName(p)}; ${p.note}` : problemName(p);
    if (p.from === p.to)
        return Decoration.line({
            attributes: {
                class: isWarning(p) ? 'cm-native-warning-line' : 'cm-native-problem-line',
                title,
            },
        }).range(state.doc.lineAt(p.from).from);
    return Decoration.mark({
        class: isWarning(p) ? 'cm-native-warning' : 'cm-native-problem',
        attributes: { title },
    }).range(p.from, p.to);
}

export const sourceProblems = StateField.define({
    create: () => Decoration.none,
    update(value, transaction) {
        if (transaction.docChanged) value = Decoration.none;
        for (const effect of transaction.effects)
            if (effect.is(problemUpdate))
                value = Decoration.set(
                    effect.value
                        .filter((p) => p.from <= p.to && p.to <= transaction.state.doc.length)
                        .map((p) => mark(p, transaction.state)),
                    true,
                );
        return value;
    },
    provide: (field) => EditorView.decorations.from(field),
});
