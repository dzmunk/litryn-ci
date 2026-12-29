import { assert, test } from '../../testing/browser_harness';
import { numberField } from './number_field';
import { provenance } from './provenance';

const CLEAR = 'rgba(0, 0, 0, 0)';

test('a field and its mark say where its value comes from, and lead to the style', async (root) => {
    const edited: string[] = [];
    const reset: string[] = [];
    const size = numberField({ label: 'Size', unit: 'pt', compact: true });
    const mark = provenance(size, {
        label: 'Size',
        from: { origin: 'default', source: "the engine's default" },
        onEdit: (style) => edited.push(style),
        onReset: () => reset.push('size'),
    });
    root.append(size.element);
    const shows = () => getComputedStyle(mark, '::after').backgroundColor;
    assert.equal(shows(), CLEAR, 'no mark for a default');
    mark.set({ origin: 'inherited', source: 'the style body', style: 'body' });
    const grey = shows();
    assert.ok(grey !== CLEAR, 'one for a value from a style');

    // The field itself says it too, under its name.
    size.control.dispatchEvent(new PointerEvent('pointerover', { bubbles: true }));
    await new Promise((resolve) => setTimeout(resolve, 650));
    const tip = document.body.querySelector('.kit-tooltip');
    const lines = [...(tip?.children ?? [])].map((line) => line.textContent);
    assert.equal(lines.join('|'), 'Size|From the style body', 'the tooltip');
    root.dispatchEvent(new PointerEvent('pointerover', { bubbles: true }));

    const menu = () => document.body.querySelector<HTMLElement>('[role=menu]')!;
    mark.click();
    const notes = [...menu().querySelectorAll('p')].map((p) => p.textContent);
    assert.equal(
        notes.join('|'),
        'From the style body|A value set here overrides it.',
        'where it comes from and how to override it',
    );
    const items = () => [...menu().querySelectorAll('button')];
    assert.equal(
        items()
            .map((b) => b.textContent)
            .join(),
        'Edit Style…',
        'nothing to reset',
    );
    items()[0]!.click();
    assert.equal(edited.join(), 'body', 'that style');

    mark.set({ origin: 'overridden', source: 'this paragraph' });
    assert.ok(![grey, CLEAR].includes(shows()), 'another for one written here');
    mark.click();
    assert.equal(
        items()
            .map((b) => b.textContent)
            .join(),
        'Reset',
        'to be reset',
    );
    items()[0]!.click();
    assert.equal(reset.join(), 'size', 'reset');
});
