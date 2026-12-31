import { test } from 'node:test';
import assert from 'node:assert/strict';
import { pageTextChoice } from './page_text';

/** A page whose text may hold a caret, placed by the person or brought by a publication, with
 * what is on its way to it. */
function page() {
    const state = { caret: '' as '' | 'placed' | 'brought', typing: false, landing: false };
    const settled = () => !state.typing && !state.landing;
    const preview = {
        selectionState: () => ({
            story: 'notes',
            nativeSelection: state.caret
                ? { collapsed: true, target: 0, anchor: 0, focus: 0 }
                : null,
            places: null,
            brought: state.caret === 'brought',
            focusPage: 0,
            pages: 1,
        }),
        clearSelection: () => void (state.caret = ''),
    };
    const text = pageTextChoice(
        {
            frame: { contentWindow: { litrynPreview: preview } as unknown as Window },
            get landing() {
                return state.landing;
            },
            upToDate: settled,
        },
        () => state.typing,
    );
    return { state, text, holds: () => !!text.selection()?.nativeSelection };
}

test('a choice takes the caret from the text, and a caret placed after it gives it back', () => {
    const { state, text, holds } = page();
    state.caret = 'placed';
    assert.equal(holds(), true);
    text.leave();
    assert.equal(state.caret, '');
    assert.equal(holds(), false);
    state.caret = 'placed';
    assert.equal(holds(), true);
    assert.equal(state.caret, 'placed');
});

test('a caret an Undo given before the choice brings goes; one given after it stays', () => {
    const { state, text, holds } = page();
    state.landing = true;
    text.leave();
    // A press elsewhere while the Undo lands does not let its caret take the choice.
    text.acted();
    state.landing = false;
    state.caret = 'brought';
    assert.equal(holds(), false);
    assert.equal(state.caret, '');
    text.acted();
    state.caret = 'brought';
    assert.equal(holds(), true);
});

test('letters landing keep their caret until they have, and then it goes', () => {
    const { state, text, holds } = page();
    state.caret = 'placed';
    state.typing = true;
    text.leave();
    assert.equal(state.caret, 'placed');
    assert.equal(holds(), false);
    state.typing = false;
    state.caret = 'brought';
    assert.equal(holds(), false);
    assert.equal(state.caret, '');
});

test('a caret the person places while letters land stays once they have', () => {
    const { state, text, holds } = page();
    state.typing = true;
    text.leave();
    text.acted();
    state.typing = false;
    state.caret = 'placed';
    assert.equal(holds(), true);
    assert.equal(state.caret, 'placed');
});

test('another document starts with nothing chosen before it', () => {
    const { state, text, holds } = page();
    text.leave();
    text.forget();
    state.caret = 'brought';
    assert.equal(holds(), true);
});
