import { test } from 'node:test';
import assert from 'node:assert/strict';
import { documentFocused, type Publication } from './publication_state';

// Whether an adopted publication keeps the keyboard on the page (EDITOR_APP "One keyboard owner").
const body = { id: 'body' },
    frame = { id: 'frame' },
    source = { id: 'source' };
const page = (active: unknown, continuing: boolean) => {
    Object.assign(globalThis, { document: { activeElement: active, body } });
    return documentFocused({
        state: { frame },
        deps: { continuation: { active: continuing } },
    } as unknown as Publication);
};

test('the page keeps the keyboard where it has it, or where no one has it while typing goes on', () => {
    assert.equal(page(frame, false), true);
    assert.equal(page(frame, true), true);
    assert.equal(page(body, true), true);
    assert.equal(page(null, true), true);
    assert.equal(page(body, false), false);
});

test('letters landing after the person went to Source or a field leave the keyboard there', () => {
    assert.equal(page(source, true), false);
    assert.equal(page(source, false), false);
});
