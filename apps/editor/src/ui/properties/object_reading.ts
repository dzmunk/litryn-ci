// The chosen object's reading, for what shows it (Properties, the toolbar). While its next reading
// is on its way what was read last stands, in use: a field keeps the keyboard and what is typed in
// it, and a write names the object it showed, which its command checks. Another choice, another
// document or a reading without the object ends that.
import type { EditorState } from '../../state/slices';
import type { UiContext } from '../shell/context';

/** An object's document and key, by which what stands is known. */
const named = (document: string | null, key: string) => `${document}:${key}`;

/** The object chosen while the graph held is not yet the one of its publication, the document's
 * revision and the pages shown; '' otherwise. */
export function awaited({ selection, session, publication, model }: EditorState) {
    const { subject } = selection;
    const at = model.publishing?.key;
    const read =
        at?.document === session.document &&
        at.revision === session.revision &&
        at.publication === publication.id;
    return subject.kind === 'object' && !(read && at.publication === subject.publication)
        ? named(session.document, subject.key)
        : '';
}

/** Renders what `read` reads of the chosen object, null for none of its kind. */
export function watchObject<T extends { key: string; document: string }>(
    ui: UiContext,
    read: (state: EditorState) => T | null,
    render: (facts: T | null) => void,
    same: (a: T | null, b: T | null) => boolean,
) {
    let shown = '';
    return ui.store.watch(
        (state) => ({ facts: read(state), waiting: awaited(state) }),
        ({ facts, waiting }) => {
            if (!facts && waiting && waiting === shown) return;
            shown = facts ? named(facts.document, facts.key) : '';
            render(facts);
        },
        (a, b) => a.waiting === b.waiting && same(a.facts, b.facts),
    );
}
