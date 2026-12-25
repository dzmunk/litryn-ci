// Properties for an object a call made in text (EDITOR_APP "Objects in text"): the command whose
// call made it, which selects that call in Source where the document's own file writes it.
// Nothing here changes the object: it changes where its call is written.
import type { EditorState, MadeSubject } from '../../state/slices';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { panelSection } from '../kit/section';
import { runCommand, type UiContext } from '../shell/context';

const madeSubject = (state: EditorState): MadeSubject | null => {
    const subject = state.selection.subject;
    return subject.kind === 'made' ? subject : null;
};

const sameMade = (a: MadeSubject | null, b: MadeSubject | null) =>
    a?.what === b?.what && !a?.source === !b?.source;

export function createMadeProperties(ui: UiContext) {
    const root = make('div', 'properties');
    const section = panelSection({ title: 'Command', test: 'in-text.made' });
    const row = make('div', 'properties__row');
    const note = make('p', 'properties__note');
    section.body.append(row, note);
    root.append(section);
    const unwatch = ui.store.watch(
        madeSubject,
        (made) => {
            if (!made) return row.replaceChildren();
            const name = `\\${made.what}`;
            const call = made.source
                ? button({
                      label: name,
                      variant: 'quiet',
                      title: 'Show its call in Source',
                      test: 'in-text.made-call',
                      onClick: () => void runCommand(ui, 'selection.show-in-source'),
                  })
                : make('span', 'properties__value', name);
            row.replaceChildren(make('span', 'properties__label', 'Made by'), call);
            note.textContent = made.source
                ? 'It changes where that call is written.'
                : 'That call is written in a file this document includes.';
        },
        sameMade,
    );
    return { root, destroy: unwatch };
}
