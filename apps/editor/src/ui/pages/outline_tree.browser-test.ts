import { assert, test } from '../../testing/browser_harness';
import { outlineTree } from './outline_tree';

const row = (kind: 'heading' | 'figure' | 'table', level: number, label: string, more = {}) => ({
    kind,
    level,
    label,
    reading: true,
    generated: false,
    ...more,
});
const rows = [
    row('heading', 1, '1 Rivers'),
    row('heading', 2, '1.1 The weir'),
    row('figure', 0, 'Figure 1 The sluice'),
    row('heading', 2, '1.2 The ford', { reading: false }),
    row('table', 0, 'Table 1 Depths', { generated: true }),
    row('heading', 1, '2 Coasts'),
];

test('the Outline nests headings by level, tagged, with tables and figures in closed groups', (root) => {
    const chosen: number[] = [];
    const t = outlineTree({ choose: (i) => chosen.push(i), reveal: () => {}, refer: () => {} });
    root.append(t.element);
    t.show(rows);
    const shown = () =>
        [...t.element.querySelectorAll<HTMLElement>('[data-test="outline.entry"]')].map(
            (r) => `${r.getAttribute('aria-level')} ${r.textContent}`,
        );
    assert.equal(
        shown().join('|'),
        '1 1 RiversH1|2 1.1 The weirH2|2 1.2 The fordH2 · not in reading order|1 2 CoastsH1|' +
            '1 Tables1|1 Figures1',
        'headings open by level, then the groups closed',
    );
    t.highlight(1);
    const selected = t.element.querySelector('[aria-selected="true"]');
    assert.equal(selected?.textContent, '1.1 The weirH2', "the caret's heading is selected");
    assert.equal(chosen.length, 0, 'showing the caret chooses nothing');
    (t.element.querySelector('[data-test-key="0"]') as HTMLElement).click();
    assert.equal(chosen.join(), '0', 'a click chooses its entry');
    (t.element.querySelector('[data-test-key="tables"]') as HTMLElement).click();
    assert.equal(chosen.join(), '0', 'a group is no entry');
});

test("an Outline row's menu shows it in Source or refers to it, not when generated", (root) => {
    const done: string[] = [];
    const t = outlineTree({
        choose: () => {},
        reveal: (i) => done.push(`reveal ${i}`),
        refer: (i) => done.push(`refer ${i}`),
    });
    root.append(t.element);
    t.show(rows);
    const menuAt = (key: string) => {
        const r = t.element.querySelector<HTMLElement>(`[data-test-key="${key}"]`)!;
        r.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true }));
        const menu = document.body.lastElementChild as HTMLElement;
        assert.equal(menu.dataset.test, 'outline.menu', 'its row menu');
        return menu;
    };
    menuAt('1').querySelector<HTMLElement>('[data-test="outline.reference"]')!.click();
    menuAt('1').querySelector<HTMLElement>('[data-test="outline.menu-reveal"]')!.click();
    assert.equal(done.join(), 'refer 1,reveal 1', 'on the row under the pointer');
    t.element.querySelector<HTMLElement>('[data-test-key="tables"] .kit-tree__disclosure')!.click();
    const generated = menuAt('4').querySelector<HTMLButtonElement>(
        '[data-test="outline.reference"]',
    )!;
    assert.ok(
        generated.disabled || generated.getAttribute('aria-disabled') === 'true',
        'a generated entry has no reference',
    );
    document.body.lastElementChild?.remove();
});
