import { assert, test } from '../../testing/browser_harness';
import { list } from './list';

test('a list selects by arrows, opens by Enter and keeps the selection across new rows', (root) => {
    const selected: string[] = [],
        opened: string[] = [];
    const l = list({
        label: 'Pages',
        rowTest: 'kit.row',
        onSelect: (k) => selected.push(k),
        onOpen: (k) => opened.push(k),
    });
    root.append(l);
    l.setRows(['1', '2', '3'].map((key) => ({ key, label: `Page ${key}` })));
    const press = (key: string) => l.dispatchEvent(new KeyboardEvent('keydown', { key }));
    press('ArrowDown');
    press('ArrowDown');
    press('Enter');
    assert.equal(selected.join(), '1,2', 'arrows select');
    assert.equal(opened.join(), '2', 'Enter opens');
    assert.equal(l.getAttribute('aria-activedescendant'), l.children[1].id, 'active row');
    assert.equal((l.children[1] as HTMLElement).dataset.test, 'kit.row', 'row hook');
    l.setRows(['2', '4'].map((key) => ({ key, label: `Page ${key}` })));
    assert.equal(l.selected, '2', 'the selection survives new rows');
});

test('a long name stands whole on lines of its own, its detail under it', (root) => {
    const l = list({ label: 'Styles' });
    root.style.width = '160px';
    root.append(l);
    l.setRows([
        { key: 'a', label: 'press.subsection-title-with-rule', detail: 'press library, read-only' },
        { key: 'b', label: 'body', detail: '2 uses' },
    ]);
    const [name, short] = [...l.querySelectorAll<HTMLElement>('.kit-list__label')];
    const [detail, beside] = [...l.querySelectorAll<HTMLElement>('.kit-list__detail')];
    assert.ok(name!.scrollWidth <= name!.clientWidth, 'not cut');
    const line = short!.getBoundingClientRect().height;
    assert.ok(name!.getBoundingClientRect().height > 1.5 * line, 'on more than one line');
    const under = detail!.getBoundingClientRect().top >= name!.getBoundingClientRect().bottom - 1;
    assert.ok(under, 'its detail under it');
    assert.equal(
        Math.round(beside!.getBoundingClientRect().top),
        Math.round(short!.getBoundingClientRect().top),
        'a short name has its detail beside it',
    );
});

test('an empty list says so, and an error replaces it', (root) => {
    const l = list({ label: 'Swatches' });
    root.append(l);
    l.setEmpty('No swatches');
    const note = l.querySelector('p')!;
    assert.equal(note.textContent, 'No swatches', 'empty');
    l.setError('Unreadable');
    assert.ok(note.hasAttribute('data-error') && note.textContent === 'Unreadable', 'error');
});
