import { readFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';
import { storyBody } from './story_fixture.mjs';
const bytes = readFileSync(new URL('../examples/editor-archive.litryn', import.meta.url));
assert.equal(bytes.length, 4398);
assert.equal(
    createHash('sha256').update(bytes).digest('hex'),
    '7d88a6cf948e8a9973264b2e26ac7cc24e41397ce2feff81df5c050c082a13bd',
);
export const archive = {
    name: 'archive',
    source: bytes.toString('utf8'),
    paragraphs: 7,
    sha256: createHash('sha256').update(bytes).digest('hex'),
};
assert.deepEqual(
    storyBody(archive.source, 'archive')
        .split('\n\n')
        .map((p) => p.split(/\s+/u).length),
    [90, 103, 99, 96, 95, 94, 89],
);
assert(archive.source.endsWith('\n') && !archive.source.endsWith('\n\n'));
