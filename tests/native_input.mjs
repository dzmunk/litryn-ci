import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
// Synthetic state/negative controls. Real OS traces and native source histories
// are separate acceptance requirements; these objects cannot prove browser trust.
const sandbox = { window: {}, TextEncoder };
vm.runInNewContext(fs.readFileSync('cli/native_input.js', 'utf8'), sandbox);
let sequences = 0;
const fixture = (editContext = false, signal) => {
    const handlers = new Map(),
        requests = [],
        reports = [];
    const register = (name, fn, options) => {
        handlers.set(name, fn);
        options?.signal?.addEventListener('abort', () => handlers.delete(name), { once: true });
    };
    const sink = { value: '', ownerDocument: {}, addEventListener: register };
    sink.ownerDocument.activeElement = sink;
    sink.ownerDocument.addEventListener = (name, fn, options) =>
        register('document-' + name, fn, options);
    sink.ownerDocument.defaultView = {
        addEventListener: (name, fn, options) => register('window-' + name, fn, options),
    };
    if (editContext)
        sink.editContext = {
            text: '',
            updateText() {
                this.text = '';
            },
            updateSelection() {},
            addEventListener: register,
        };
    let selected = { target: 0, anchor: 1, focus: 4 },
        active = true;
    const adapter = sandbox.window.litrynNativeInput({
        sink,
        signal,
        eligible: () => active,
        selection: () => selected,
        submit: (text, selection, bytes) => requests.push({ text, selection, bytes: [...bytes] }),
        report: (title) => reports.push(title),
    });
    const event = (type, extra = {}) => {
        const e = {
            isTrusted: true,
            cancelable: true,
            inputType: '',
            isComposing: false,
            data: '',
            preventDefault() {
                this.prevented = true;
            },
            ...extra,
        };
        handlers.get(type)?.(e);
        return e;
    };
    return {
        adapter,
        requests,
        reports,
        sink,
        event,
        handlers,
        replace: () => (selected = { ...selected }),
        retire: () => (active = false),
    };
};
const finalInput = (f, data = '日本', extra = {}) =>
    f.event('input', {
        inputType: 'insertCompositionText',
        isComposing: false,
        cancelable: false,
        data,
        ...extra,
    });
for (const first of ['beforeinput', 'end-input', 'end-beforeinput']) {
    const f = fixture();
    f.event('compositionstart');
    for (const data of ['に', '日本']) {
        f.event('compositionupdate', { data });
        f.event('beforeinput', {
            inputType: 'insertCompositionText',
            isComposing: true,
            cancelable: false,
            data,
        });
        assert.equal(f.requests.length, 0);
    }
    if (first === 'beforeinput')
        f.event('beforeinput', { inputType: 'insertFromComposition', data: '日本' });
    f.event('compositionend', { data: '日本' });
    if (first !== 'beforeinput') assert.equal(f.requests.length, 0, 'end alone never commits');
    if (first === 'end-beforeinput')
        f.event('beforeinput', { inputType: 'insertFromComposition', data: '日本' });
    else finalInput(f);
    for (let i = 0; i < 3; i++) {
        f.event('beforeinput', { inputType: 'insertText', data: '日本' });
        finalInput(f);
        f.event('compositionend', { data: '日本' });
    }
    assert.equal(f.requests.length, 1);
    assert.equal(f.requests[0].text, '日本');
    assert.equal(f.adapter.keydown({ isTrusted: true, key: 'Enter' }), true);
    f.adapter.keydown({ isTrusted: true, key: '日' });
    f.event('beforeinput', { inputType: 'insertText', data: '日本' });
    assert.equal(f.requests.length, 2, 'independent identical text must not be swallowed');
    sequences++;
}
for (const invalid of ['', '\n', '\r', '\0', '\ud800', 'x'.repeat(65537)]) {
    const f = fixture();
    f.event('compositionstart');
    f.event('compositionend', { data: invalid });
    finalInput(f, invalid);
    assert.equal(f.requests.length, 0);
    sequences++;
}
for (const cancel of [
    (f) => f.adapter.cancel(),
    (f) => f.replace(),
    (f) => f.retire(),
    (f) => (f.sink.ownerDocument.activeElement = null),
    (f) => f.event('document-pointerdown'),
    (f) => f.event('document-pointermove'),
    (f) => f.event('window-blur'),
    (f) => (f.sink.ownerDocument.hasFocus = () => false),
    (f) => f.adapter.keydown({ isTrusted: true, key: 'Tab' }),
    (f) => f.event('blur'),
    (f) => f.adapter.keydown({ isTrusted: true, key: 'Escape' }),
    (f) => f.event('paste', { clipboardData: { getData: () => 'X' } }),
    (f) => f.event('compositionstart'),
]) {
    for (const afterEnd of [false, true]) {
        const f = fixture();
        f.event('compositionstart');
        if (afterEnd) f.event('compositionend', { data: '日本' });
        cancel(f);
        f.event('compositionend', { data: '日本' });
        finalInput(f);
        assert.equal(f.requests.length, 0);
        sequences++;
    }
}
for (const data of ['é', 'e\u0301', '👩‍👩‍👧‍👦', '🇩🇰', '한글', '中文']) {
    const f = fixture();
    f.event('compositionstart');
    f.event('compositionend', { data });
    assert.equal(f.requests.length, 0);
    finalInput(f, data);
    assert.equal(f.requests.length, 1);
    assert.deepEqual(f.requests[0].bytes, [...new TextEncoder().encode(data)]);
    sequences++;
}
for (const terminal of [
    { isTrusted: false },
    { isComposing: true },
    { inputType: 'insertText' },
    { data: '' },
    { data: '別' },
]) {
    const f = fixture();
    f.event('compositionstart');
    f.event('compositionend', { data: '日本' });
    finalInput(f, '日本', terminal);
    assert.equal(f.requests.length, 0);
    sequences++;
}
for (const end of [null, { isTrusted: false, data: '日本' }, { data: '' }]) {
    const f = fixture();
    f.event('compositionstart');
    if (end) f.event('compositionend', end);
    finalInput(f);
    assert.equal(f.requests.length, 0, 'unassociated/nontrusted final cannot commit');
    sequences++;
}
for (const trusted of [false, true]) {
    const f = fixture();
    let reads = 0;
    const e = f.event('paste', {
        isTrusted: trusted,
        clipboardData: {
            getData: (type) => {
                reads++;
                assert.equal(type, 'text/plain');
                return 'é';
            },
        },
    });
    assert.equal(e.prevented, true);
    assert.equal(reads, Number(trusted));
    assert.equal(f.requests.length, Number(trusted));
    f.event('beforeinput', { inputType: 'insertFromPaste', data: 'é' });
    f.event('input');
    assert.equal(f.requests.length, Number(trusted));
    sequences++;
}
// Clipboard normalization is distinct from composition admission. The real
// adapter must capture one current selection and consume trailing paste events.
for (const editContext of [false, true]) {
    for (const [raw, expected] of [
        ['a\nb', 'a\nb'],
        ['é\r\n\\strong{x}\r\n\n', 'é\n\\strong{x}\n\n'],
        ['\r', '\n'],
        ['\n\n', '\n\n'],
        ['x'.repeat(65536), 'x'.repeat(65536)],
    ]) {
        const f = fixture(editContext);
        f.event('paste', { clipboardData: { getData: () => raw } });
        assert.equal(f.requests.length, 1, 'admitted multiline clipboard submits once');
        assert.equal(f.requests[0].text, expected);
        assert.deepEqual(f.requests[0].bytes, [...new TextEncoder().encode(expected)]);
        f.event('beforeinput', { inputType: 'insertFromPaste', data: raw });
        f.event('input');
        assert.equal(f.requests.length, 1);
        sequences++;
    }
    for (const raw of [
        '',
        '\0',
        'a\u0001b',
        'a\u007fb',
        '\ud800',
        'x'.repeat(65537),
        'é'.repeat(32769),
    ]) {
        const f = fixture(editContext);
        f.event('paste', { clipboardData: { getData: () => raw } });
        assert.equal(f.requests.length, 0);
        sequences++;
    }
    for (const disturb of [
        (f) => f.retire(),
        (f) => (f.sink.ownerDocument.activeElement = null),
        (f) => f.event('compositionstart'),
    ]) {
        const f = fixture(editContext);
        disturb(f);
        f.event('paste', { clipboardData: { getData: () => 'a\nb' } });
        assert.equal(f.requests.length, 0);
        sequences++;
    }
}
// EditContext controls replay the proved event protocol, not an OS trust oracle.
const ecUpdate = (f, text, end = 0, extra = {}) =>
    f.event('textupdate', { text, updateRangeStart: 0, updateRangeEnd: end, ...extra });
const ecFormats = (f, length = 0, extra = {}) =>
    f.event('textformatupdate', { getTextFormats: () => Array(length).fill({}), ...extra });
for (const data of ['日本', 'e\u0301', '👩‍👩‍👧‍👦']) {
    const f = fixture(true);
    f.event('compositionstart');
    ecUpdate(f, data);
    ecFormats(f, 1);
    f.event('characterboundsupdate');
    assert.equal(f.requests.length, 0);
    ecUpdate(f, data, data.length);
    ecFormats(f);
    assert.equal(f.requests.length, 0);
    f.event('compositionend', { data });
    assert.equal(f.requests.length, 1);
    assert.equal(f.requests[0].text, data);
    ecUpdate(f, data);
    ecFormats(f);
    f.event('compositionend', { data });
    assert.equal(f.requests.length, 1);
    f.adapter.keydown({ isTrusted: true, key: '日' });
    ecUpdate(f, data);
    assert.equal(f.requests.length, 2);
    sequences++;
}
for (const disturb of [
    (f) => ecFormats(f, 1),
    (f) => f.event('characterboundsupdate'),
    (f) => f.event('blur'),
    (f) => f.event('document-pointerdown'),
    (f) => f.event('document-pointermove'),
    (f) => f.event('window-blur'),
    (f) => (f.sink.ownerDocument.hasFocus = () => false),
    (f) => f.adapter.keydown({ isTrusted: true, key: 'Tab' }),
    (f) => f.adapter.selectionChanged(),
    (f) => f.replace(),
    (f) => f.retire(),
    (f) => (f.sink.ownerDocument.activeElement = null),
    (f) => f.adapter.keydown({ isTrusted: true, key: 'Process', keyCode: 229 }),
    (f) => ecFormats(f, 0, { isTrusted: false }),
    (f) => f.event('compositionstart'),
    (f) => f.adapter.keydown({ isTrusted: true, key: 'Escape' }),
]) {
    const f = fixture(true);
    f.event('compositionstart');
    ecUpdate(f, '日本');
    ecFormats(f);
    disturb(f);
    f.event('compositionend', { data: '日本' });
    assert.equal(f.requests.length, 0);
    sequences++;
}
for (const extra of [
    { isTrusted: false },
    { updateRangeStart: 1 },
    { updateRangeEnd: 5 },
    { text: '\n' },
    { text: '\ud800' },
    { text: 'X'.repeat(65537) },
]) {
    const f = fixture(true);
    f.event('compositionstart');
    ecUpdate(f, '日本', 0, extra);
    ecFormats(f);
    f.event('compositionend', { data: '日本' });
    assert.equal(f.requests.length, 0);
    sequences++;
}
for (const end of [{ isTrusted: false, data: '日本' }, { data: '' }, { data: '別' }]) {
    const f = fixture(true);
    f.event('compositionstart');
    ecUpdate(f, '日本');
    ecFormats(f);
    f.event('compositionend', end);
    assert.equal(f.requests.length, 0);
    sequences++;
}
for (const preedit of [false, true]) {
    const f = fixture(true);
    f.event('compositionstart');
    if (preedit) {
        ecUpdate(f, '日本');
        ecFormats(f, 1);
    }
    f.event('compositionend', { data: '日本' });
    assert.equal(f.requests.length, 0, 'end without final triple refuses');
    sequences++;
}
{
    const f = fixture(true);
    f.event('compositionstart', { isTrusted: false });
    ecUpdate(f, '日本');
    ecFormats(f);
    f.event('compositionend', { data: '日本' });
    assert.equal(f.requests.length, 0);
    sequences++;
}
console.log(`native input adapter: ${sequences} event-order/payload/cancellation sequences`);

for (const editContext of [false, true]) {
    const owner = new AbortController(),
        other = new AbortController();
    const old = fixture(editContext, owner.signal),
        current = fixture(editContext, other.signal);
    assert(old.handlers.size > 10);
    owner.abort();
    assert.equal(
        old.handlers.size,
        0,
        'Publication abort removes sink, context, document and window registrations',
    );
    old.event('compositionstart');
    old.event('compositionend', { data: 'X' });
    finalInput(old, 'X');
    assert.equal(old.requests.length, 0);
    assert(current.handlers.size > 10, 'Independent current publication listeners survive');
    other.abort();
    assert.equal(current.handlers.size, 0);
}
console.log(
    'native input publication listener disposal: textarea/EditContext and independent owners',
);

// Committed text no current caret takes (an edit landing, no caret) is refused visibly, never
// dropped silently: typed text in the textarea and an EditContext insertion each report it.
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    f.retire();
    if (editContext) f.event('textupdate', { text: 'a', updateRangeStart: 0, updateRangeEnd: 0 });
    else f.event('beforeinput', { inputType: 'insertText', data: 'a' });
    assert.equal(f.requests.length, 0);
    assert.deepEqual(f.reports, ['Input refused'], `refused visibly (EditContext ${editContext})`);
}
console.log('native input refusal: typed text no current caret takes is reported, not dropped');
