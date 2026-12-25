import { assert, test } from '../../testing/browser_harness';
import { showNotice } from './notice';

test('a refusal stands beside its place within the pane that holds it, never over the panel beside', (root) => {
    const pane = document.createElement('div');
    pane.style.cssText = 'position:fixed;left:100px;top:0;width:400px;height:300px';
    const notice = document.createElement('span');
    root.id = 'authoring-workspace';
    root.append(pane, notice);
    const shown = (x: number) => {
        showNotice(notice, 'Nothing moved', 'refusal', new DOMRect(x, 40, 2, 16), pane);
        return { left: parseFloat(notice.style.left), width: parseFloat(notice.style.maxWidth) };
    };
    // A place at the pane's right edge: the whole message keeps inside the pane.
    const right = shown(495);
    assert.ok(right.left + right.width <= 500, `ends at ${right.left + right.width}`);
    // One at its left edge, or scrolled a little past it: still not over what stands before it.
    assert.ok(shown(90).left >= 100, 'starts within the pane');
    // With room, it starts at the place.
    assert.equal(shown(112).left, 112, 'starts at its place');
    // A side panel over the pane, as in a narrow window: the message ends where the panel starts.
    const panel = document.createElement('aside');
    panel.id = 'publishing-panel';
    panel.style.cssText = 'position:fixed;left:380px;top:0;width:120px;height:300px';
    root.append(panel);
    const beside = shown(360);
    assert.ok(beside.left >= 100 && beside.left + beside.width <= 380, 'stands clear of the panel');
    panel.remove();
    // A confirmation has no place: it stands in the status bar.
    showNotice(notice, 'Saved', 'confirmation', null, pane);
    assert.equal(notice.style.left, '', 'a confirmation is not placed');
});
