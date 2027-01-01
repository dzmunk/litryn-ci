// The document's problems marked in the source: a range is underlined, an empty one marks its line.
// A mark's tooltip says its problem's text and, asked for as the pointer comes over it, what
// follows that (for a value in error, what its option takes). An edit moves the marks it does not
// take away; those of the text it makes are drawn once it is acknowledged.
import { StateEffect, StateField, type EditorState, type Text } from '@codemirror/state';
import { Decoration, EditorView } from '@codemirror/view';
import type { Problem } from '../protocol';
import { problemName } from './problem_names';
import type { SourceDeps } from './source_projection';

/** Replaces the marks with the problems of the acknowledged source. */
export const problemUpdate = StateEffect.define<readonly Problem[]>();

function mark(p: Problem, state: EditorState) {
    const named = p.code >= 4000 ? 'cm-native-warning' : 'cm-native-problem',
        attributes = { 'data-tooltip': problemName(p), 'data-problem': String(p.key) };
    return p.from === p.to
        ? Decoration.line({ class: `${named}-line`, attributes }).range(
              state.doc.lineAt(p.from).from,
          )
        : Decoration.mark({ class: named, attributes }).range(p.from, p.to);
}

export const sourceProblems = StateField.define({
    create: () => Decoration.none,
    update(value, transaction) {
        value = value.map(transaction.changes);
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

/** Has the tooltip of a mark say what follows its problem's text, asked for once of each in the
 * text that stands. The view may write the mark's attributes again, so it is said at each visit. */
export function problemTips(session: SourceDeps['session']) {
    const known = new WeakMap<Element, { doc: Text; said: Promise<string | undefined> }>();
    async function ask(key: number) {
        const { current } = session,
            problem = current?.problems.find((p) => p.key === key);
        if (!current || !problem) return;
        const [details] = await session.queryProblems([problem], current);
        return details?.note && `${problemName(problem)}; ${details.note}`;
    }
    return EditorView.domEventHandlers({
        pointerover({ target }, view) {
            const element = (target as Element).closest<HTMLElement>('[data-problem]'),
                { doc } = view.state;
            if (!element) return;
            let asked = known.get(element);
            if (asked?.doc !== doc) {
                // Where the source changes meanwhile, or the host is gone, its text stands alone.
                const said = ask(Number(element.dataset.problem)).catch(() => undefined);
                known.set(element, (asked = { doc, said }));
            }
            void asked.said.then((said) => said && (element.dataset.tooltip = said));
        },
    });
}
