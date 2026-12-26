import { assert, test } from '../../testing/browser_harness';
import type { PublishingState } from '../../protocol';
import { sharedPanel } from './shared_values';

test('a shared definition keeps a focused draft only for the same document and expression', (root) => {
    const { show } = sharedPanel(root, () => {});
    const list = root;
    const changes: string[] = [];
    const render = (owner: string, expression: string, readers: number) => {
        const graph = {
            values: [
                {
                    id: 'gap',
                    start: 10,
                    length: expression.length,
                    spelled: expression,
                    expression,
                    readers,
                },
            ],
            bindings: [],
        } as unknown as PublishingState;
        show(owner, graph, '', (change) => {
            if (change.kind === 'value-set')
                changes.push(owner + '/' + readers + '/' + change.expression);
        });
        return list.querySelector('input')!;
    };
    const field = render('a', '2pt', 2);
    const button = list.querySelector<HTMLButtonElement>('li button')!;
    field.focus();
    field.value = '12pt';
    field.setSelectionRange(1, 2);
    assert.equal(render('a', '2pt', 3), field, 'stable input');
    assert.equal(field.value, '12pt', 'draft');
    assert.equal(document.activeElement, field, 'focus');
    assert.equal(field.selectionStart, 1, 'selection start');
    assert.equal(field.selectionEnd, 2, 'selection end');
    assert.ok(list.textContent?.includes('3 readers'), 'fresh reader count');
    button.click();
    assert.equal(changes.join(), 'a/3/12pt', 'current reading');
    const changed = render('a', '4pt', 3);
    assert.equal(changed.value, '4pt', 'changed source wins');
    changed.value = '5pt';
    assert.equal(render('b', '4pt', 3).value, '4pt', 'another document has no draft');
    button.click();
    assert.equal(changes.length, 1, 'detached button has no authority');
});

test("a field's Use fixed value outlasts a reading that still lists its binding", (root) => {
    const { show } = sharedPanel(root, () => {});
    const fixes: string[] = [];
    // The object `box` reads gap at `start`, or no longer does (`listed` false).
    const render = (readers: number, start: number, listed = true) => {
        const graph = {
            values: [
                { id: 'gap', start: 10, length: 3, spelled: '2pt', expression: '2pt', readers },
            ],
            bindings: listed
                ? [{ owner: 'box', field: 'width', start, length: 3, value: 0, spelled: '2pt' }]
                : [],
        } as unknown as PublishingState;
        show('a', graph, 'box', (change) => {
            if (change.kind === 'value-fix') fixes.push(`${readers}/${change.starts.join()}`);
        });
        return root.querySelector<HTMLButtonElement>('[data-relationship-field="width"] button');
    };
    const fix = render(1, 40)!;
    fix.focus();
    assert.equal(render(2, 40), fix, 'the same button through a new reading');
    assert.equal(document.activeElement, fix, 'with the keyboard');
    fix.click();
    assert.equal(fixes.join(), '2/40', 'written as the reading now shown has it');
    const moved = render(2, 44)!;
    assert.ok(moved !== fix && !fix.isConnected, 'a binding elsewhere is a row of its own');
    fix.click();
    assert.equal(fixes.length, 1, 'the row gone writes nothing');
    assert.equal(render(2, 44, false), null, 'a binding no longer listed takes its row away');
    assert.ok(!moved.isConnected && root.querySelector('h3')!.hidden, 'and the heading');
});
