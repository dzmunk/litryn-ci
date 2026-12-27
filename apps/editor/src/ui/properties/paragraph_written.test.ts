import { test } from 'node:test';
import assert from 'node:assert/strict';
import { initialState, type EditorState, type ParagraphReading } from '../../state/slices';
import { writtenFields } from './paragraph_written';

/** The fields of the paragraph in `scopes`, nearest first, its text in the style Text, by the first
 * `indents` of the scopes and, where one more is, by that style for its indents. */
function fields(scopes: ParagraphReading['scopes'], indents: number) {
    const state = initialState();
    const session = { ...state.session, document: '1', revision: '1' };
    const styles = [{ id: 'Text' }, { id: 'Lead' }];
    const publishing = {
        key: { document: '1', revision: '1', publication: 'p' },
        graph: { styles },
        written: {
            Text: { 'start-indent': '3pt', leading: '14pt' },
            Lead: { 'end-indent': '7pt', color: 'red' },
        },
    };
    const model = { ...state.model, publishing } as unknown as EditorState['model'];
    const reading = { scopes, indents } as ParagraphReading;
    return writtenFields({ ...state, session, model }, reading, 'Text');
}
const scope = (own: boolean, style: string, written: Record<string, string>) => ({
    own,
    cell: false,
    after: null,
    style,
    fields: Object.entries(written),
});
const block = scope(false, 'Lead', { 'start-indent': '20mm', 'space-after': '3pt' });

test('a paragraph takes the indents of the blocks round it and of its text', () => {
    const inBlock = fields([block], 2);
    assert.equal(inBlock.values['start-indent'], '20mm');
    assert.equal(inBlock.origins['start-indent']!.source, 'an enclosing block');
    assert.equal(inBlock.values['end-indent'], '7pt', 'of the style that block names');
    assert.equal(fields([], 1).values['start-indent'], '3pt', 'of its text’s style');
});

test('what an item adds its indents to is no value of its own', () => {
    // An item of its own in a \block: only its own scope writes its indents.
    const item = fields([scope(true, '', { 'end-indent': '5pt' }), block], 1);
    assert.equal(item.values['start-indent'], '', 'written nowhere');
    assert.equal(item.origins['start-indent']!.origin, 'default');
    assert.equal(item.values['end-indent'], '5pt');
    assert.equal(item.origins['end-indent']!.source, 'this paragraph');
    // What else the \block, its style and the text's give, the item takes.
    assert.deepEqual(
        ['space-after', 'color', 'leading'].map((name) => item.values[name]),
        ['3pt', 'red', '14pt'],
    );
    // One of an item's several paragraphs writes none of them.
    const several = fields([scope(false, '', { 'start-indent': '9pt' }), block], 0);
    assert.equal(several.values['start-indent'], '');
});
