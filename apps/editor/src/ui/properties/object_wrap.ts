// Wrap belongs to the selected page object, or to the entry that paints this decoration.
// No generated node becomes a general-purpose edit target.
import { switchControl } from '../kit/switch';
import { wrapFrame, wrapNode } from '../../edits/object_change';
import { parseLength } from '../../edits/pages';
import type { EditorState } from '../../state/slices';
import { make } from '../kit/dom';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { committer, refusal } from './field_commit';
import { type Build, showBound } from './field_rows';
import { type WrapFacts, wrapRows } from './wrap_rows';

function selected(state: EditorState) {
    const { subject } = state.selection;
    const read = state.model.publishing;
    if (
        subject.kind !== 'object' ||
        (!subject.key && subject.decoration === undefined) ||
        !read ||
        read.key.document !== state.session.document ||
        read.graph.outcome !== 0 ||
        read.key.publication !== subject.publication
    )
        return null;
    const frame = wrapFrame(read.graph, subject.key);
    if (frame) return { subject, at: read.key, frame };
    const row = wrapNode(read.graph, subject.key, subject.decoration);
    if (!row?.values) return null;
    const { wrap, wrapSide, wrapGap } = row.values;
    const facts: WrapFacts = {
        wrap,
        wrapSide,
        wrapGap: wrapGap === 'edges' ? '' : wrapGap,
        wrapGapEdges: wrapGap === 'edges',
        line: row.kind === 'instance',
    };
    return { subject, at: read.key, facts };
}

export function createObjectWrap(ui: UiContext) {
    const section = panelSection({ title: 'Text wrap', test: 'properties.wrap' });
    const commit = committer(ui);
    const error = refusal(make('p'));
    let current: ReturnType<typeof selected> = null;
    const rows: Build<WrapFacts> = {
        bound: [],
        paints: [],
        corner: 'all',
        edge: 'top',
        redraw: () => {},
        write(field, marked, text) {
            if (!current) return;
            const { subject, at } = current;
            let value;
            if (field === 'wrap-gap') {
                const length = parseLength(text ? text + 'pt' : '0');
                if (typeof length === 'string') return error.show(marked, length);
                value = length.numerator === '0' ? null : length;
            } else value = text === 'none' || text === 'largest' ? null : text;
            commit(marked, 'object.wrap', { subject, at, field, value }, error);
        },
    };
    const ignore = switchControl({
        label: 'Ignore text wrap',
        test: 'frame.wrap-ignore',
        onChange: (on) => {
            if (!current?.frame) return;
            const { subject, at } = current;
            commit(
                { element: ignore, control: ignore },
                'object.wrap',
                { subject, at, field: 'wrap-ignore', value: on ? true : null },
                error,
            );
        },
    });
    const fields = wrapRows(rows, false);
    section.body.append(ignore, ...fields, error.element);
    const destroy = ui.store.watch(
        selected,
        (next) => {
            current = next;
            section.hidden = !next;
            if (!next) return;
            ignore.hidden = !next.frame;
            for (const field of fields) field.hidden = !!next.frame;
            if (next.frame) ignore.checked = next.frame.wrapIgnore;
            else for (const bound of rows.bound) showBound(bound, next.facts);
        },
        (a, b) => a?.at === b?.at && a?.subject === b?.subject,
    );
    return { root: section, destroy };
}
