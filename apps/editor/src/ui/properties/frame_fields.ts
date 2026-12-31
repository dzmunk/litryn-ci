// The same frame settings in Properties and in the context toolbar. The latter
// puts a glyph in place of each label, keeping the accessible name and tooltip.
import { say } from '../../messages/say';
import { compactField } from '../kit/field';
import { numberField } from '../kit/number_field';
import { type Build, length, option, type Spec, titled } from './field_rows';
import type { FrameFacts } from './object_facts';

type Fields = Pick<Build<FrameFacts>, 'bound' | 'write'>;
type Hook = Pick<Spec, 'test' | 'lead'>;
const VERTICAL = titled(['top', 'center', 'bottom', 'justify']);

/** Text along a path has no box to stand in. */
export const alongPath = (f: FrameFacts) => (f.along ? say('properties.along-path') : '');

export function columnFields(b: Fields, count: Hook, gap: Hook) {
    const columns = numberField({
        label: 'Columns',
        test: count.test,
        onCommit: (value) => b.write('columns', columns, value),
    });
    compactField(columns, { icon: 'columns' });
    b.bound.push({ field: columns, show: (f) => ({ value: f.columns }) });
    const gutter = { label: 'Gutter', test: gap.test, lead: { icon: 'gutter' } };
    return [
        columns.element,
        length(b, 'gutter', gutter, (f) => ({ value: f.lengths.gutter })),
    ] as const;
}

export function textInsetFields(b: Fields, inset: Hook, alignment: Hook) {
    return [
        length(b, 'inset', { label: 'Inset', ...inset }, (f) => ({ value: f.lengths.inset })),
        option(b, 'vertical-align', { label: 'Vertical align', ...alignment }, VERTICAL, (f) => ({
            value: f.verticalAlign,
            off: alongPath(f),
        })),
    ] as const;
}
