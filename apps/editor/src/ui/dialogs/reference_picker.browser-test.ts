import { assert, test } from '../../testing/browser_harness';
import { createReferencePicker } from './reference_picker';
import type { KitChoice } from '../kit/dropdown';

const ROWS = [
    { kind: 'Heading', text: '1 Tides', shows: ['label', 'number', 'title', 'page'] },
    { kind: 'Equation', text: '(1)', shows: ['label', 'number', 'page'] },
    { kind: 'Page', text: 'map', shows: ['page'] },
];

test('the Reference dialog narrows its targets, offers what each may show, and inserts', async () => {
    const chosen: [number, string][] = [];
    const picker = createReferencePicker();
    const open = (shown: string) =>
        picker.open({ rows: ROWS, shown, choose: (i, s) => void chosen.push([i, s]) });
    open('label');
    const d = picker.root;
    const hook = (name: string) => d.querySelector<HTMLElement>(`[data-test="${name}"]`)!;
    const find = hook('reference.find').querySelector('input')!;
    const shows = hook('reference.shows').querySelector<KitChoice>('.kit-dropdown__trigger')!;
    const rows = () =>
        [...d.querySelectorAll<HTMLElement>('[data-test="reference.target"]')].map(
            (r) => r.textContent,
        );
    assert.ok(d.open, 'open');
    assert.equal(document.activeElement, find, 'Find takes the keyboard');
    assert.equal(rows().join(' | '), '1 TidesHeading | (1)Equation | mapPage', 'every target');
    assert.equal(
        shows.choices.map((o) => o.value).join(' '),
        'label number title page',
        'the first chosen; a titled heading shows any',
    );
    find.value = 'equ';
    find.dispatchEvent(new Event('input'));
    assert.equal(rows().join(' | '), '(1)Equation', 'Find narrows by kind and text');
    assert.equal(shows.choices.length, 3, 'an equation has no title to show');
    shows.value = 'number';
    shows.dispatchEvent(new Event('change'));
    find.dispatchEvent(new KeyboardEvent('keydown', { key: 'Enter' }));
    assert.equal(JSON.stringify(chosen), '[[1,"number"]]', 'Enter inserts the chosen one');
    assert.ok(!d.open, 'and closes');
    open('page');
    assert.equal(rows().length, 3, 'opened again, Find is empty');
    assert.equal(shows.value, 'page', 'a page reference shows the page first');
    find.value = 'nothing like it';
    find.dispatchEvent(new Event('input'));
    assert.equal(rows().length, 0, 'nothing matches');
    assert.ok((hook('reference.insert') as HTMLButtonElement).disabled, 'nothing to insert');
    find.value = 'map';
    find.dispatchEvent(new Event('input'));
    hook('reference.insert').click();
    assert.equal(JSON.stringify(chosen[1]), '[2,"page"]', 'Insert refers to the page');
    d.remove();
});
