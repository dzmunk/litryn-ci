import { EditorState } from '@codemirror/state';
import { EditorView } from '@codemirror/view';
import { openSearchPanel, search } from '@codemirror/search';
import { assert, test } from '../../testing/browser_harness';
import { findBar, openReplace } from './find_bar';

const hook = (root: ParentNode, name: string) =>
    root.querySelector<HTMLElement>(`[data-test="${name}"]`)!;

test('the find bar counts matches, steps through them and replaces them', (root) => {
    const view = new EditorView({
        state: EditorState.create({
            doc: 'alpha beta alpha gamma Alpha',
            extensions: [search({ top: true, literal: true, createPanel: findBar })],
        }),
        parent: root,
    });
    openSearchPanel(view);
    const text = hook(root, 'search.text') as HTMLInputElement;
    assert.equal(document.activeElement, text, 'opened, it focuses its field');
    text.value = 'alpha';
    text.dispatchEvent(new Event('input'));
    assert.equal(hook(root, 'search.count').textContent, '3 matches', 'case-blind count');
    hook(root, 'search.match-case').click();
    assert.equal(hook(root, 'search.match-case').getAttribute('aria-pressed'), 'true', 'pressed');
    assert.equal(hook(root, 'search.count').textContent, '2 matches', 'case-sensitive count');
    hook(root, 'search.next').click();
    assert.equal(hook(root, 'search.count').textContent, '1 of 2', 'the selected match');
    openReplace(view);
    const replacement = hook(root, 'search.replacement') as HTMLInputElement;
    assert.ok((hook(root, 'search.replace-panel') as HTMLDetailsElement).open, 'replace row');
    replacement.value = 'omega';
    replacement.dispatchEvent(new Event('input'));
    hook(root, 'search.replace-all').click();
    assert.equal(view.state.doc.toString(), 'omega beta omega gamma Alpha', 'replace all');
    assert.equal(hook(root, 'search.count').textContent, 'No matches', 'nothing left');
    view.destroy();
});
