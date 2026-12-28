import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { CommandContext } from './registry';
import { storySpecs } from './story_commands';

test('a composer chosen in the story list acts only on its own graph revision', async () => {
    const calls: unknown[] = [];
    const current = { document: '2', revision: '7' };
    const session = { current, changePublishing: (...args: unknown[]) => calls.push(args) };
    const context = { services: { session } } as unknown as CommandContext;
    const run = storySpecs.find((spec) => spec.id === 'story.set-composer')!.run!;
    const choice = { document: '2', value: 'line', selected: { story: 'unplaced', revision: '7' } };
    assert.equal((await run(context, choice))?.kind, 'ok');
    assert.deepEqual(calls, [
        [
            {
                kind: 'story-composition',
                story: 'unplaced',
                field: 'composer',
                inherit: false,
                value: 1,
            },
            '2',
            '7',
        ],
    ]);
    current.revision = '8';
    assert.equal((await run(context, choice))?.kind, 'refused');
    current.document = '3';
    current.revision = '7';
    assert.equal((await run(context, choice))?.kind, 'refused');
    assert.equal(calls.length, 1);
});
