import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingChange } from '../protocol';
import { problemText } from './session_queries';
import { refusedValue, treeRefusal } from './session_refusals';

const reason = (await problemText(3014))!;
const said = (intention: PublishingChange) => refusedValue(intention, reason).message;
const inText = (name: string, value: string): PublishingChange => ({
    kind: 'text-object-set',
    story: 'text',
    figure: 0,
    options: [[name, value]],
});

test('an option of an object in text is refused by its name, whether emptied or given', () => {
    assert.equal(said(inText('width', '')), `Width cannot be left out: ${reason}.`);
    assert.equal(said(inText('fill', 'nowhere')), `Fill nowhere: ${reason}.`);
});

test("a wrap and a line's way are refused by the field's label, on a page and in text", () => {
    const onPage = (field: string, value: string | null, edge?: string) =>
        ({ kind: 'page-tree', action: 'set', ids: ['#1'], field, value, edge }) as PublishingChange;
    assert.equal(said(onPage('wrap', 'outline')), `Wrap outline: ${reason}.`);
    assert.equal(said(onPage('wrap-side', null)), `Side cannot be left out: ${reason}.`);
    assert.equal(said(onPage('wrap-gap', '-1pt', 'left')), `Left gap -1pt: ${reason}.`);
    assert.equal(said(inText('wrap-side', 'left')), `Side left: ${reason}.`);
    assert.equal(said(inText('wrap-gap', '-1pt')), `Gap -1pt: ${reason}.`);
    assert.equal(said(inText('wrap-gap.outside', '-1pt')), `Outside gap -1pt: ${reason}.`);
    assert.equal(said(onPage('turn-at', '-1mm')), `First turn -1mm: ${reason}.`);
    assert.equal(said(inText('label-side', 'under')), `Label side under: ${reason}.`);
    // Another field of the page's tree has no words of its own.
    assert.equal(said(onPage('opacity', null)), `This change cannot be made: ${reason}.`);
});

test('only an image is refused as one; a change with no words of its own says it cannot be made', () => {
    const image = { kind: 'image-edit', operation: 'fit-once', imageId: '#1' } as PublishingChange;
    assert.equal(said(image), `Image refused: ${reason}.`);
    const line: PublishingChange = { kind: 'graphic-line', graphic: '#1', part: 'cap', value: 'x' };
    assert.equal(said(line), `This change cannot be made: ${reason}.`);
});

test('a value a group cannot take is refused by what its field takes', () => {
    const given = (field: string, part?: string, value: unknown = { rgb: [0, 0, 0] }) =>
        ({ kind: 'page-tree', action: 'set', ids: ['#1'], field, part, value }) as PublishingChange;
    const why = (reason: string, change: PublishingChange) => treeRefusal(reason, change).message;
    assert.equal(why('geometry', given('opacity')), 'An opacity is from 0% to 100%.');
    assert.equal(why('geometry', given('shadow', 'blur')), 'This length is zero or more.');
    assert.match(why('geometry', given('glow', 'paint')), /^Enter a colour as #rrggbb/);
    // Any other reason stands, and a move's geometry is its place.
    assert.equal(why('unknown', given('opacity')), 'That layer no longer exists.');
    const move: PublishingChange = { kind: 'page-tree', action: 'translate', ids: ['#1'] };
    assert.equal(why('geometry', move), 'That would move a member off its page.');
});
