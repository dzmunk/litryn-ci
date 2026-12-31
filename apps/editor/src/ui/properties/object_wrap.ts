// Properties' Text wrap (LANGUAGE §5), one set of rows for whatever text wraps: an object on a page
// or in an artwork, a decoration's entry, and an object in text. A text frame has one switch
// instead, whether its text passes the wraps that reach it. No generated node becomes a
// general-purpose edit target.
import { type TextWrap, wrapChange } from '../../commands/text_wrap';
import { wrapFrame } from '../../edits/object_change';
import type { EditorState } from '../../state/slices';
import { make } from '../kit/dom';
import { showRead } from '../kit/field';
import { panelSection } from '../kit/section';
import { switchControl } from '../kit/switch';
import type { UiContext } from '../shell/context';
import { committer, refusal, turned } from './field_commit';
import { watchObject } from './object_reading';
import { wrapRows } from './wrap_rows';
import { watchWrap } from './wrap_watch';

/** The text frame chosen, under the reading it was chosen on. */
function frame(state: EditorState) {
    const { subject } = state.selection;
    const read = state.model.publishing;
    if (
        subject.kind !== 'object' ||
        !read ||
        read.key.document !== state.session.document ||
        read.graph.outcome !== 0 ||
        read.key.publication !== subject.publication
    )
        return null;
    const chosen = wrapFrame(read.graph, subject.key);
    const { document } = read.key;
    return chosen
        ? { key: subject.key, document, subject, at: read.key, ignores: chosen.wrapIgnore }
        : null;
}

export function createObjectWrap(ui: UiContext) {
    const section = panelSection({ title: 'Text wrap', test: 'properties.wrap' });
    const commit = committer(ui);
    const error = refusal(make('p'));
    let framed: ReturnType<typeof frame> = null;
    let wrapped: TextWrap | null = null;
    const ignore = switchControl({
        label: 'Ignore text wrap',
        test: 'frame.wrap-ignore',
        onChange: (on) => {
            if (!framed) return;
            const { subject, at } = framed;
            const arg = { subject, at, field: 'wrap-ignore', value: on ? true : null };
            commit(turned(ignore, on), 'object.wrap', arg, error);
        },
    });
    const rows = wrapRows((field, name, value, edge) => {
        if (!wrapped) return;
        const { command, arg } = wrapChange(wrapped, name, value, edge);
        commit(field, command, arg, error);
    });
    section.body.append(ignore, ...rows.elements, error.element);
    const shown = () => {
        ignore.hidden = !framed;
        section.hidden = !framed && !wrapped;
    };
    const unwatch = [
        watchObject(
            ui,
            frame,
            (next) => {
                framed = next;
                if (next) showRead(ignore, () => void (ignore.checked = next.ignores));
                shown();
            },
            (a, b) => a?.at === b?.at && a?.subject === b?.subject,
        ),
        watchWrap(ui, (wrap, another) => {
            wrapped = wrap;
            rows.show(wrap, another);
            shown();
        }),
    ];
    return { root: section, destroy: () => unwatch.forEach((stop) => stop()) };
}
