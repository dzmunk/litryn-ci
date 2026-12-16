import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { PublishingChange } from '../protocol';
import { problemText } from './session_queries';
import { refusedValue } from './session_refusals';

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

test('only an image is refused as one; a change with no words of its own says it cannot be made', () => {
    const image = { kind: 'image-edit', operation: 'fit-once', imageId: '#1' } as PublishingChange;
    assert.equal(said(image), `Image refused: ${reason}.`);
    const line: PublishingChange = { kind: 'graphic-line', graphic: '#1', part: 'cap', value: 'x' };
    assert.equal(said(line), `This change cannot be made: ${reason}.`);
});
