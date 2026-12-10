import { test } from 'node:test';
import assert from 'node:assert/strict';
import { EditorState } from '@codemirror/state';
import { atomsIn, atomsUpdate, sourceAtoms } from './source_atoms';

// a E9 b FF FE c NUL, shown with one unit each for the three atoms.
const given = { atoms: [1, 1, 1, 3, 3, 2, 5, 6, 1], bytes: () => new Uint8Array() };
const acknowledged = () =>
    EditorState.create({ doc: 'a�b�c�', extensions: sourceAtoms }).update({
        effects: atomsUpdate.of(given),
    }).state;

test('the acknowledged atoms, in a range', () => {
    const state = acknowledged();
    assert.deepEqual(atomsIn(state, 0, state.doc.length), given.atoms);
    assert.deepEqual(atomsIn(state, 2, 5), [3, 3, 2]);
    assert.deepEqual(atomsIn(state, 2, 3), []);
});

test('edits since carry the atoms they leave and drop the ones they replace', () => {
    let state = acknowledged();
    // Typed before the first, and the second deleted.
    state = state.update({ changes: { from: 0, insert: 'xy' } }).state;
    state = state.update({ changes: { from: 5, to: 6 } }).state;
    assert.equal(state.doc.toString(), 'xya�bc�');
    assert.deepEqual(atomsIn(state, 0, state.doc.length), [3, 1, 1, 6, 6, 1]);
    assert.deepEqual(atomsIn(state, 4, 7), [6, 6, 1]);
    // Typing beside an atom keeps it; replacing it with text drops it.
    state = state.update({ changes: { from: 6, to: 7, insert: 'é' } }).state;
    assert.deepEqual(atomsIn(state, 0, state.doc.length), [3, 1, 1]);
    // The next acknowledgement's atoms replace them.
    state = state.update({ effects: atomsUpdate.of({ ...given, atoms: [0, 0, 1] }) }).state;
    assert.deepEqual(atomsIn(state, 0, state.doc.length), [0, 0, 1]);
});
