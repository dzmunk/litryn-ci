// The problems Export's question names (LANGUAGE "Problems and their stand-ins"): each problem's
// text and its Show in Source, which selects the problem's bytes while the source is the one the
// question was asked about.
import { EditorView } from '@codemirror/view';
import type { Problem } from '../../protocol';

interface ShowPorts {
    /** Source. */
    readonly view: EditorView;
    /** Whether the source is still the one asked about. */
    asked(): boolean;
    /** Closes Export and shows Source. */
    show(): void;
}

/** One item per problem, read by `said`. */
export function problemItems(
    problems: readonly Problem[],
    said: (problem: Problem) => string,
    ports: ShowPorts,
) {
    return problems.map((problem) => {
        const row = document.createElement('li');
        row.textContent = `${said(problem)}. `;
        const button = document.createElement('button');
        button.type = 'button';
        button.className = 'kit-button';
        button.dataset.test = 'export.problem-show';
        button.textContent = 'Show in Source';
        button.addEventListener('click', () => {
            if (!ports.asked() || problem.to > ports.view.state.doc.length) return;
            ports.show();
            ports.view.dispatch({
                selection: { anchor: problem.from, head: problem.to },
                effects: EditorView.scrollIntoView(problem.from, { y: 'center', x: 'start' }),
            });
            ports.view.focus();
        });
        row.append(button);
        return row;
    });
}
