import { test } from 'node:test';
import assert from 'node:assert/strict';
import { artworkNames } from './picture_names';

test('the artworks the source declares, each once', () => {
    assert.deepEqual(
        artworkNames('\\artwork(buoy){}\n\\artwork( can-2 , inputs: ()){}\\artwork(buoy){}'),
        ['buoy', 'can-2'],
    );
});
