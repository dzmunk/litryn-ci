// What the Insert menu's items ask and give the session, over Source's range: their source and where
// it goes. The session's own tests hold what it makes of them (tests/test_editor_session_inserts.c).
import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Refusal, say } from '../messages/say';
import { SELECTED, selectedInSource } from '../testing/selected_edit_fixture';
import type { InsertImage } from '../state/events';
import { insertItem } from './structure_commands';

const PICTURED =
    '\\artwork(buoy){}\n\\artwork( can-2 , inputs: ()){}\n\\image("../x.png")\\image( "a/r.png", width: 1in)';
const sentBy = async (name: string, text?: string) => {
    const { context, asked, sent, said } = selectedInSource({ text });
    await insertItem(context, name);
    assert.deepEqual([asked, said], [[], []], name);
    return sent;
};
const insert = (place: string, text: string) => [{ kind: 'insert', ...SELECTED, place, text }];

test('each item puts in its source where it belongs, asking nothing', async () => {
    for (const [name, place, text] of [
        ['title', 'first', '\\title{}'],
        ['footnote', 'behind', '\\footnote{}'],
        ['endnote', 'behind', '\\endnote{}'],
        ['endnotes', 'block', '\\endnotes'],
        ['contents', 'block', '\\contents(depth: 3)'],
        ['table-contents', 'block', '\\contents(\\table)'],
        ['figure-contents', 'block', '\\contents(\\figure)'],
        ['inline-shape', 'line', '\\rectangle(width: 3mm, height: 3mm, fill: black)'],
        ['tab', 'line', '\\tab'],
        ['discretionary-hyphen', 'line', '\\-'],
        ['page-break', 'break', '\\break(page)'],
        ['column-break', 'break', '\\break(column)'],
        ['frame-break', 'break', '\\break(frame)'],
    ] as const)
        assert.deepEqual(await sentBy(name), insert(place, text), name);
});

test('Image and Figure ask which file, even when the document names another', async () => {
    const file = { digest: 'cd'.repeat(32), png: 'AX8=' };
    for (const [name, place] of [
        ['inline-image', 'line'],
        ['figure', 'block'],
    ] as const) {
        for (const stale of ['none', 'revision', 'selection']) {
            const { context, sent, said } = selectedInSource({ text: PICTURED });
            const requests: InsertImage[] = [];
            context.events.on('insert-image', (answer) => void requests.push(answer));
            await insertItem(context, name);
            assert.deepEqual([requests.length, sent, said], [1, [], []]);
            if (stale === 'revision')
                Object.assign(context.services.session.current!, { revision: '8' });
            if (stale === 'selection')
                context.services.input.selectionCommand = () => ({
                    ...SELECTED,
                    to: SELECTED.to + 1,
                });
            await requests[0]!(file);
            const change = {
                kind: 'image-edit',
                operation: 'insert',
                imageId: '',
                ...file,
                ...SELECTED,
                place,
            };
            assert.deepEqual(
                [sent, said],
                stale === 'none' ? [[change], []] : [[], [say('editor.changed-meanwhile')]],
            );
        }
    }
});

test('an artwork insert uses the first artwork the document declares', async () => {
    for (const [name, place, text] of [
        ['inline-artwork', 'line', '\\buoy'],
        ['artwork-figure', 'block', '\\figure{\n  \\buoy(alt: "")\n  \\caption{Caption}\n}'],
    ] as const)
        assert.deepEqual(await sentBy(name, PICTURED), insert(place, text), name);
    for (const [name, why] of [
        ['inline-artwork', say('text.no-artwork')],
        ['artwork-figure', say('text.no-artwork')],
    ] as const) {
        const { context, sent, said } = selectedInSource();
        await insertItem(context, name);
        assert.deepEqual([sent, said], [[], [why]], name);
    }
});

test('a table is made of the columns and rows asked for, a word in each cell', async () => {
    const answered = async (columns: string, rows: string) => {
        const { context, sizes, sent, said } = selectedInSource();
        await insertItem(context, 'table');
        assert.equal(sizes.length, 1, 'separate counts for columns and rows');
        const size = sizes[0]!;
        assert.deepEqual(
            [size.title, size.columns, size.rows, size.action, sent],
            ['Table', '3', '3', 'Insert', []],
        );
        const refused = await size.choose(columns, rows);
        assert.deepEqual(said, []);
        return { refused, sent };
    };
    const headed = `\\table(header-rows: 1){\n  \\row{Heading | Heading}\n${'  \\row{Text | Text}\n'.repeat(2)}}`;
    assert.deepEqual(await answered('2', '3'), { refused: null, sent: insert('block', headed) });
    assert.deepEqual(await answered('1', '1'), {
        refused: null,
        sent: insert('block', '\\table{\n  \\row{Text}\n}'),
    });
    for (const [columns, rows] of [
        ['0', '3'],
        ['21', '3'],
        ['3', '51'],
        ['3', '0'],
        ['1.2', '2'],
        ['1', 'three'],
    ] as const)
        assert.deepEqual(await answered(columns, rows), {
            refused: say('edits.table-size'),
            sent: [],
        });
    assert.equal((await answered('20', '50')).refused, null);
});

test('a formula is asked for: the words selected first where it goes over them', async () => {
    for (const [name, value, place, text] of [
        ['math', 'ords.', 'line', '\\(x^2\\)'],
        ['equation', '', 'block', '\\equation{x^2}'],
    ] as const) {
        const { context, asked, sent } = selectedInSource({ text: 'One w ords. \n' });
        await insertItem(context, name);
        assert.equal(asked[0]!.value, value);
        assert.equal(await asked[0]!.choose('x^2'), null);
        assert.deepEqual(sent, insert(place, text));
    }
});

test('a refusal is said, or given back to the dialog that asked; a hyphen stands where it is', async () => {
    const why = new Refusal('Not here.');
    const refusing = {
        answer: () => {
            throw why;
        },
    };
    const plain = selectedInSource(refusing);
    await insertItem(plain.context, 'footnote');
    assert.deepEqual(plain.said, ['Not here.']);
    const asking = selectedInSource(refusing);
    await insertItem(asking.context, 'equation');
    assert.equal(await asking.asked[0]!.choose('}'), 'Not here.');
    assert.deepEqual(asking.said, []);
    const same = selectedInSource({ answer: () => ({ committed: false }) });
    await insertItem(same.context, 'discretionary-hyphen');
    assert.deepEqual(same.said, [say('edits.hyphen-before-hyphen')]);
});
