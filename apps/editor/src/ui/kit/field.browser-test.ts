import { assert, test } from '../../testing/browser_harness';
import { whyAt } from './barred';
import { checkField } from './check_field';
import { numberField } from './number_field';
import { selectField } from './select_field';
import { textField } from './field';

const key = (target: HTMLElement, k: string, shiftKey = false) =>
    target.dispatchEvent(new KeyboardEvent('keydown', { key: k, shiftKey, bubbles: true }));

test('a text field commits on Enter, and Escape restores the committed value', (root) => {
    const seen: string[] = [];
    const f = textField({
        label: 'Name',
        value: 'Body',
        test: 'kit.text',
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    assert.equal(f.element.dataset.test, 'kit.text', 'hook');
    assert.equal(f.control.labels?.[0]?.textContent, 'Name', 'labelled');
    f.control.value = 'Caption';
    key(f.control, 'Enter');
    f.control.value = 'Caption draft';
    key(f.control, 'Escape');
    assert.equal(f.control.value, 'Caption', 'Escape restores');
    assert.equal(seen.join(), 'Caption', 'one commit');
});

test('a value read leaves what is typed in a field, and Escape shows it', (root) => {
    const seen: string[] = [];
    const onCommit = (v: string) => seen.push(v);
    for (const f of [
        textField({ label: 'Name', value: '1', onCommit }),
        numberField({ label: 'Size', value: '1', onCommit }),
    ]) {
        root.append(f.element);
        const name = f.label.textContent!;
        f.control.focus();
        f.value = '3';
        assert.equal(f.control.value, '3', `${name}: focused and untouched, it shows it`);
        f.control.value = '2';
        f.value = '4';
        assert.equal(f.control.value, '2', `${name}: typing goes on`);
        f.setMixed(true);
        assert.equal(f.control.value, '2', `${name}: over values that differ too`);
        f.setMixed(false);
        f.value = '5';
        key(f.control, 'Escape');
        assert.equal(f.control.value, '5', `${name}: the last read`);
        f.setMixed(true);
        key(f.control, 'Enter');
        assert.equal(seen.join(), '', `${name}: Enter writes nothing where nothing is typed`);
    }
});

test('a field shows mixed, error, disabled and loading as attributes', (root) => {
    const f = numberField({ label: 'Leading', value: '12pt', unit: 'pt' });
    root.append(f.element);
    f.setMixed(true);
    assert.ok(f.element.hasAttribute('data-mixed'), 'mixed');
    assert.equal(f.control.placeholder, 'Mixed', 'says Mixed');
    assert.equal(f.control.value, '', 'empty when mixed');
    f.setMixed(false);
    f.setError('Not a length');
    assert.ok(f.element.hasAttribute('data-error'), 'error');
    assert.ok(f.control.hasAttribute('aria-invalid'), 'invalid');
    const message = root.querySelector(`#${f.control.getAttribute('aria-describedby')}`);
    assert.equal(message?.textContent, 'Not a length', 'described by its message');
    f.setError(null);
    assert.ok(!f.element.hasAttribute('data-error'), 'error cleared');
    f.setDisabled('Its shape gives it.');
    assert.ok(f.control.disabled, 'disabled');
    assert.equal(whyAt(f.label), 'Its shape gives it.', 'its label says why too');
    assert.equal(f.control.getAttribute('aria-description'), 'Its shape gives it.', 'to a reader');
    f.setDisabled('');
    assert.equal(whyAt(f.label), '', 'usable again');
    f.setLoading(true);
    assert.ok(f.element.hasAttribute('aria-busy') && f.control.disabled, 'loading');
});

test('a field with the focus is disabled only once it is left', (root) => {
    const f = textField({ label: 'Title', value: 'Lower Reach' });
    root.append(f.element);
    f.control.focus();
    f.control.value = 'Upper';
    f.setDisabled('It is read-only.');
    assert.ok(!f.control.disabled, 'not disabled under the person');
    assert.equal(document.activeElement, f.control, 'keeps the focus');
    assert.equal(f.control.value, 'Upper', 'keeps what is typed');
    f.setDisabled('');
    f.control.blur();
    assert.ok(!f.control.disabled, 'enabled again before it was left: stays enabled');
    f.control.focus();
    f.setDisabled('It is read-only.');
    f.control.blur();
    // A page without the system's focus is sent no focus events: this is the one leaving sends.
    if (!document.hasFocus())
        f.control.dispatchEvent(new FocusEvent('focusout', { bubbles: true }));
    assert.ok(f.control.disabled, 'disabled when left');
    assert.equal(whyAt(f.element), 'It is read-only.', 'and says why');
});

test('a number field keeps the spelling, refuses others and steps the last term', (root) => {
    const seen: string[] = [];
    const f = numberField({
        label: 'Width',
        value: '92mm',
        unit: 'mm',
        units: ['mm', 'pt'],
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    f.control.value = '100mm+3pt';
    key(f.control, 'Enter');
    key(f.control, 'ArrowUp');
    key(f.control, 'ArrowDown', true);
    assert.equal(seen.join('|'), '100mm + 3pt|100mm + 4pt|100mm - 6pt', 'commits');
    f.control.value = 'wide';
    key(f.control, 'Enter');
    assert.ok(f.element.hasAttribute('data-error'), 'refused');
    assert.equal(f.value, '100mm - 6pt', 'the committed value stays');
});

test('a select with no value is mixed until a choice', (root) => {
    const f = selectField({
        label: 'Style',
        choices: [
            { value: 'body', label: 'Body' },
            { value: 'caption', label: 'Caption' },
        ],
        value: null,
    });
    root.append(f.element);
    assert.equal(f.control.value, '', 'nothing chosen');
    assert.equal(f.control.textContent, 'Mixed', 'says Mixed');
    assert.ok(f.element.hasAttribute('data-mixed'), 'mixed');
});

test('a check field reads and takes true, false and empty, and commits a click', (root) => {
    const seen: string[] = [];
    const f = checkField({ label: 'Indent the next paragraph', onChange: (v) => seen.push(v) });
    root.append(f.element);
    assert.equal(f.control.labels?.[0]?.textContent, 'Indent the next paragraph', 'labelled');
    f.control.value = 'false';
    assert.ok(!f.control.checked && !f.control.indeterminate, 'false is clear');
    assert.equal(f.control.value, 'false', 'reads false');
    f.control.value = 'true';
    assert.ok(f.control.checked, 'true is ticked');
    f.setMixed(true);
    assert.ok(f.control.indeterminate, 'mixed is neither');
    assert.equal(f.control.value, '', 'reads empty while mixed');
    f.control.click();
    assert.equal(seen.join(), 'true', 'a click commits its value');
    assert.ok(!f.element.hasAttribute('data-mixed'), 'no longer mixed');
});
