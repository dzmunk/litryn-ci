import { assert, test } from '../../testing/browser_harness';
import { numberField } from './number_field';

const key = (target: HTMLElement, k: string, shiftKey = false) =>
    target.dispatchEvent(new KeyboardEvent('keydown', { key: k, shiftKey, bubbles: true }));
const wheel = (target: HTMLElement, deltaY: number, init: WheelEventInit = {}) =>
    target.dispatchEvent(
        new WheelEvent('wheel', { deltaY, deltaMode: 0, cancelable: true, bubbles: true, ...init }),
    );
const enter = (target: HTMLInputElement, text: string) => {
    target.value = text;
    key(target, 'Enter');
};

test('typed arithmetic is written as Litryn spells it', (root) => {
    const seen: string[] = [];
    const f = numberField({
        label: 'Size',
        value: '12pt',
        unit: 'pt',
        units: ['pt', 'mm', 'in'],
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    enter(f.control, '12pt+2');
    enter(f.control, '*1.5');
    enter(f.control, '/2');
    enter(f.control, '1in');
    enter(f.control, '10mm + 3pt');
    assert.equal(seen.join('|'), '14pt|21pt|10.5pt|1in|10mm + 3pt', 'each commit');
    enter(f.control, '/0');
    assert.ok(f.element.hasAttribute('data-error'), 'what cannot be written is refused');
    assert.equal(f.value, '10mm + 3pt', 'and the committed value stays');
});

test('a bare number takes the unit the value shown is in, where that names its own', (root) => {
    const seen: string[] = [];
    const f = numberField({
        label: 'Width',
        value: '20mm',
        units: ['mm', 'in'],
        bareUnit: (shown) => /[a-z]+$/.exec(shown)?.[0] ?? 'pt',
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    enter(f.control, '25');
    assert.equal(f.control.value, '25mm', 'shown with its unit');
    enter(f.control, '1in');
    enter(f.control, '-.5');
    enter(f.control, '');
    f.control.placeholder = '30mm';
    enter(f.control, '0');
    f.value = '';
    f.control.placeholder = '';
    enter(f.control, '7');
    enter(f.control, '1/3');
    const written = '25mm|1in|-.5in||0mm|7pt|1pt / 3';
    assert.equal(seen.join('|'), written, 'the one in force where it is empty');
});

test('the wheel steps the focused field one step per notch, and only it', (root) => {
    const seen: string[] = [];
    const f = numberField({
        label: 'Leading',
        value: '14pt',
        unit: 'pt',
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    assert.ok(wheel(f.control, -100), 'an unfocused field leaves the wheel to the panel');
    assert.equal(f.value, '14pt', 'and does not change');
    f.control.focus();
    assert.ok(!wheel(f.control, -100), 'a focused field takes the wheel');
    wheel(f.control, 3, { deltaMode: 1 });
    wheel(f.control, -20);
    assert.equal(f.value, '14pt', 'up a notch, down a line notch; a part of a notch waits');
    wheel(f.control, -20);
    assert.equal(f.value, '15pt', 'until the travel makes a notch');
    assert.ok(wheel(f.control, -100, { ctrlKey: true }), 'Ctrl with the wheel stays the zoom');
    assert.equal(seen.join('|'), '15pt|14pt|15pt', 'each step commits without a preview');
});

test('with a preview, stepping previews and Enter or leaving commits once', (root) => {
    const previews: (string | null)[] = [];
    const seen: string[] = [];
    const f = numberField({
        label: 'Tracking',
        value: '0',
        step: 10,
        onPreview: (v) => previews.push(v),
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    f.control.focus();
    key(f.control, 'ArrowUp');
    key(f.control, 'ArrowUp', true);
    assert.equal(previews.join('|'), '10|110', 'each step previewed');
    assert.equal(seen.length, 0, 'nothing committed yet');
    key(f.control, 'Enter');
    assert.equal(seen.join('|'), '110', 'one commit');
    key(f.control, 'ArrowDown');
    f.control.dispatchEvent(new FocusEvent('blur'));
    assert.equal(seen.join('|'), '110|100', 'leaving the field commits the preview');
});

test('Escape ends a preview and restores the committed value', (root) => {
    const previews: (string | null)[] = [];
    const f = numberField({
        label: 'Indent',
        value: '6pt',
        unit: 'pt',
        onPreview: (v) => previews.push(v),
        onCommit: () => assert.ok(false, 'no commit'),
    });
    root.append(f.element);
    f.control.focus();
    key(f.control, 'ArrowUp');
    const escape = new KeyboardEvent('keydown', { key: 'Escape', bubbles: true });
    let reached = false;
    root.addEventListener('keydown', () => (reached = true), { once: true });
    f.control.dispatchEvent(escape);
    assert.ok(!reached, 'Escape stays with the field while it has something to restore');
    assert.equal(f.control.value, '6pt', 'restored');
    assert.equal(previews.map(String).join('|'), '7pt|null', 'the preview ended');
});

test('an inherited field is empty, shows the value in force and steps from it', (root) => {
    const seen: string[] = [];
    const f = numberField({ label: 'Size', unit: 'pt', onCommit: (v) => seen.push(v) });
    root.append(f.element);
    f.showInherited('11pt', 'style Body');
    assert.ok(f.element.hasAttribute('data-inherited'), 'inherited');
    assert.equal(f.control.value, '', 'nothing written here');
    assert.equal(f.control.placeholder, '11pt', 'the value in force');
    assert.equal(f.control.title, 'From style Body', 'and where it comes from');
    key(f.control, 'ArrowUp');
    assert.equal(seen.join(), '12pt', 'a step writes the next value');
    assert.ok(!f.element.hasAttribute('data-inherited'), 'now written here');
    assert.equal(f.control.title, '', 'from nowhere else');
});

test('a mixed field left as it is writes nothing; what is typed in it is written', (root) => {
    const seen: string[] = [];
    const f = numberField({
        label: 'Size',
        value: '12pt',
        unit: 'pt',
        namesUnit: true,
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    f.setMixed(true);
    f.control.focus();
    f.control.blur();
    assert.equal(seen.join('|'), '', 'left');
    enter(f.control, '14');
    assert.equal(seen.join('|'), '14pt', 'typed');
});

test('the steppers step the value; a compact field hides its label but keeps its name', (root) => {
    const seen: string[] = [];
    const f = numberField({
        label: 'Leading',
        value: '14pt',
        unit: 'pt',
        compact: true,
        icon: 'leading',
        onCommit: (v) => seen.push(v),
    });
    root.append(f.element);
    const [up, down] = [...f.element.querySelectorAll('.kit-field__stepper')] as HTMLElement[];
    up!.click();
    up!.click();
    down!.click();
    assert.equal(seen.join(), '15pt,16pt,15pt', 'each step commits');
    assert.ok(f.element.classList.contains('kit-field--compact'), 'compact');
    assert.equal(f.element.dataset.tooltip, 'Leading', 'its label as its tooltip');
    assert.equal(f.control.getAttribute('aria-label'), 'Leading (pt)', 'and its name');
    assert.ok(f.element.querySelector('.kit-field__lead svg'), 'the icon leads');
});

test('count steps respect the bounds and leave typed values to the command', (root) => {
    const seen: string[] = [];
    const field = numberField({
        label: 'Lanes',
        count: { min: 2, max: 8 },
        onCommit: (v) => seen.push(v),
    });
    root.append(field.element);
    const up = field.element.querySelector<HTMLButtonElement>('.kit-field__stepper')!;
    up.click();
    key(field.control, 'ArrowDown');
    key(field.control, 'ArrowUp', true);
    up.click();
    key(field.control, 'ArrowDown');
    field.control.value = '2.0000000000000001';
    up.click();
    assert.equal(field.control.value, '2.0000000000000001', 'no rounding to a count');
    enter(field.control, '9');
    field.setDisabled(true);
    up.click();
    assert.equal(seen.join(), '2,8,7,9', 'no repeated or disabled edits');
});

test('a default unit is shown once and only a changed length commits', (root) => {
    const seen: string[] = [];
    const field = numberField({
        label: 'Stroke',
        unit: 'pt',
        namesUnit: true,
        units: ['pt', 'mm'],
        onCommit: (v) => seen.push(v),
    });
    root.append(field.element);
    enter(field.control, '2pt');
    assert.equal(field.control.value, '2', 'points are already on the label');
    enter(field.control, '2');
    enter(field.control, '2mm');
    assert.equal(field.control.value, '2mm', 'another unit stays visible');
    key(field.control, 'ArrowUp');
    assert.equal(seen.join(), '2pt,2mm,3mm', 'each distinct value and unit');
});

test('its tooltip says what the value is for', (root) => {
    const f = numberField({ label: 'Size', unit: 'pt', compact: true, onCommit: () => {} });
    root.append(f.element);
    f.setUse('for what you type next');
    assert.equal(f.element.dataset.tooltip, 'Size, for what you type next', 'after its name');
    f.setUse('');
    assert.equal(f.element.dataset.tooltip, 'Size', 'its name alone');
});
