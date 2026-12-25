// Which pane a selection on the page leaves the keyboard in (EDITOR_APP "One keyboard owner"): the
// person's own press or key there makes the page the pane, and a selection the page moves by itself
// (a restore when a publication is installed, a reveal or a placement the editor asked for) leaves
// the pane where it is, so the Source pane's caret and format states stay.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { completing } from '../testing/held_completion';
import { commandsOver } from '../testing/page_commands';

test('a selection the page restores or places leaves the pane; a press there takes it', async () => {
    const c = await completing(commandsOver, true);
    // A publication installed while the Source pane has the keyboard restores the page's selection.
    c.bridge.selection(c.win, false);
    assert.equal(c.pane.taken, 0, 'a restore on install leaves the pane');
    // A reveal of a place, its caret placed on the page.
    c.shown.caret = 4;
    c.bridge.selection(c.win, false);
    assert.equal(c.pane.taken, 0, 'a placed caret leaves the pane');
    // The person's press.
    c.shown.caret = 0;
    c.bridge.selection(c.win, true);
    assert.equal(c.pane.taken, 1, "the person's press takes the pane");
    await c.end();
});
