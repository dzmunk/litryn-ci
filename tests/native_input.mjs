import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
// Synthetic state/negative controls. Real OS traces and native source histories
// are separate acceptance requirements; these objects cannot prove browser trust.
const sandbox = { window: {}, TextEncoder, Intl };
vm.runInNewContext(fs.readFileSync('app/native_input.js', 'utf8'), sandbox);
let sequences = 0;
const fixture = (editContext = false, signal) => {
    const handlers = new Map(),
        requests = [],
        typed = [],
        reports = [],
        removes = [];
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
    // Chrome's EditContext: its text, as the page and the keyboard change it.
    if (editContext)
        sink.editContext = {
            text: '',
            updateText(start, end, text) {
                this.text = this.text.slice(0, start) + text + this.text.slice(end);
            },
            updateSelection() {},
            addEventListener: register,
        };
    let selected = { target: 0, anchor: 1, focus: 1, collapsed: true },
        active = true,
        landing = false,
        publication = 1;
    const forwarded = [];
    const adapter = sandbox.window.litrynNativeInput({
        sink,
        signal,
        eligible: () => active,
        selection: () => selected,
        submit: (text, selection, bytes, typing = false) => {
            requests.push({ text, selection, bytes: [...bytes] });
            typed.push(typing);
        },
        report: (title) => reports.push(title),
        pending: () => landing,
        forward: (kind, value) => forwarded.push([kind, value]),
        owner: () => publication,
        remove: (...deletion) => removes.push(deletion),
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
        typed,
        reports,
        removes,
        sink,
        event,
        handlers,
        replace: () => (selected = { ...selected }),
        // Between an edit's publication and the next: no selection is bound until the returned
        // function binds the next.
        unbind: () => {
            const next = { ...selected };
            selected = null;
            return () => (selected = next);
        },
        retire: () => (active = false),
        forwarded,
        // An edit is landing (the page's own, or the continuation's): typed input is forwarded.
        land: (on) => {
            landing = on;
            active = !on;
        },
        // The next publication is shown in place: a new selection, the same field.
        adopt: () => {
            publication++;
            selected = { ...selected };
        },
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
{
    // A textarea's word finished, then a space with no key between (an Android keyboard names
    // none): the space is new input, the word's duplicate final is not.
    const f = fixture();
    f.event('compositionstart');
    f.event('compositionupdate', { data: 'word' });
    f.event('compositionend', { data: 'word' });
    finalInput(f, 'word');
    f.event('beforeinput', { inputType: 'insertText', data: 'word' });
    f.event('beforeinput', { inputType: 'insertText', data: ' ' });
    assert.deepEqual(
        f.requests.map((r) => r.text),
        ['word', ' '],
    );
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
    (f) => (f.sink.ownerDocument.hasFocus = () => false),
    (f) => f.adapter.keydown({ isTrusted: true, key: 'Escape' }),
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
// The person goes elsewhere while a word is composed: a press (the caret about to move), the field
// or the window left, Tab, a paste. The word is written first, once, at the selection it began at;
// the platform's end still to come writes nothing, and says so when it holds another word.
const leavings = {
    press: (f) => f.adapter.moved(),
    blur: (f) => f.event('blur'),
    window: (f) => f.event('window-blur'),
    tab: (f) => f.adapter.keydown({ isTrusted: true, key: 'Tab' }),
    paste: (f) => f.event('paste', { clipboardData: { getData: () => 'X' } }),
};
for (const [way, leave] of Object.entries(leavings))
    for (const ended of [false, true])
        for (const last of ended ? ['日本'] : ['日本', '日本語', '']) {
            const name = `${way}, ${ended ? 'after' : 'before'} its end on '${last}'`;
            const f = fixture();
            f.event('compositionstart');
            f.event('compositionupdate', { data: '日本' });
            if (ended) f.event('compositionend', { data: '日本' });
            const at = f.requests.length;
            assert.equal(at, 0, 'composing alone writes nothing');
            leave(f);
            assert.equal(f.requests[0].text, '日本', name);
            if (!ended) f.event('compositionend', { data: last });
            finalInput(f, last);
            f.event('beforeinput', { inputType: 'insertText', data: '日本' });
            assert.deepEqual(
                f.requests.map((r) => r.text),
                way === 'paste' ? ['日本', 'X'] : ['日本'],
                name,
            );
            assert.deepEqual(f.reports, last === '日本語' ? ['Input refused'] : [], name);
            // What is typed next is new input, the same word too.
            f.adapter.keydown({ isTrusted: true, key: '日' });
            f.event('beforeinput', { inputType: 'insertText', data: '日本' });
            assert.equal(f.requests.at(-1).text, '日本', name);
            assert.equal(f.requests.length, way === 'paste' ? 3 : 2, name);
            sequences++;
        }
// A pointer passing over the page, a scroll or a press that moves no caret ends no composition.
for (const type of ['document-pointerdown', 'document-pointermove']) {
    const f = fixture();
    f.event('compositionstart');
    f.event('compositionupdate', { data: '日' });
    f.event(type);
    f.event('compositionend', { data: '日本' });
    finalInput(f);
    assert.deepEqual(
        f.requests.map((r) => r.text),
        ['日本'],
    );
    sequences++;
}
// Text changed under the word meanwhile: it is written nowhere, which is said.
for (const leave of [leavings.press, leavings.blur, leavings.tab])
    for (const change of [(f) => f.replace(), (f) => f.retire(), (f) => f.unbind()]) {
        const f = fixture();
        f.event('compositionstart');
        f.event('compositionupdate', { data: '日本' });
        change(f);
        leave(f);
        f.event('compositionend', { data: '日本' });
        finalInput(f);
        assert.deepEqual([f.requests, f.reports], [[], ['Input refused']]);
        sequences++;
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
    for (const disturb of [(f) => f.retire(), (f) => (f.sink.ownerDocument.activeElement = null)]) {
        const f = fixture(editContext);
        disturb(f);
        f.event('paste', { clipboardData: { getData: () => 'a\nb' } });
        assert.equal(f.requests.length, 0);
        sequences++;
    }
}
// EditContext controls replay a keyboard through Chrome's EditContext as the probes saw it, not
// an OS trust oracle: each change is the `textupdate` of the range it replaces, a composition's
// range is the one its last update wrote, and a commit (Chrome's CommitText) or the keyboard
// finishing it (FinishComposingText) ends it on its text.
const ecFormats = (f, length = 0, extra = {}) =>
    f.event('textformatupdate', { getTextFormats: () => Array(length).fill({}), ...extra });
const ime = (f) => (f.ime ??= { comp: null });
const ecReplace = (f, from, to, text, extra = {}) => {
    const c = f.sink.editContext;
    c.text = c.text.slice(0, from) + text + c.text.slice(to);
    return f.event('textupdate', { text, updateRangeStart: from, updateRangeEnd: to, ...extra });
};
const ecCompose = (f, text, extra = {}) => {
    const k = ime(f),
        end = f.sink.editContext.text.length;
    if (!k.comp) {
        f.event('compositionstart');
        k.comp = [end, end];
    }
    const [from, to] = k.comp;
    ecReplace(f, from, to, text, extra);
    k.comp = [from, from + text.length];
    ecFormats(f, 1);
};
const ecCommit = (f, text) => {
    const k = ime(f),
        end = f.sink.editContext.text.length;
    const [from, to] = k.comp ?? [end, end];
    ecReplace(f, from, to, text);
    if (!k.comp) return;
    k.comp = null;
    ecFormats(f);
    f.event('compositionend', { data: text });
};
const ecFinish = (f) => {
    const k = ime(f);
    const [from, to] = k.comp;
    k.comp = null;
    ecFormats(f);
    f.event('compositionend', { data: f.sink.editContext.text.slice(from, to) });
};
// The keyboard composing again text already in the field (a word it corrects).
const ecRecompose = (f, from, to) => {
    ime(f).comp = [from, to];
    f.event('compositionstart');
};
const ecType = (f, text) => ecCommit(f, text);
const ecDelete = (f, count) => {
    const end = f.sink.editContext.text.length;
    ecReplace(f, end - count, end, '');
};
const texts = (f) => f.requests.map((r) => r.text);
// Committed by Chrome's commit and by the keyboard finishing its composition, once; the field
// keeps the text, and text typed next is new input with no key between.
for (const data of ['日本', 'é', '👩‍👩‍👧‍👦'])
    for (const end of ['commit', 'finish']) {
        const f = fixture(true);
        ecCompose(f, [...data][0]);
        f.event('characterboundsupdate');
        ecCompose(f, data);
        assert.equal(f.requests.length, 0, 'a composition is never written before its end');
        if (end === 'commit') ecCommit(f, data);
        else ecFinish(f);
        assert.deepEqual(texts(f), [data]);
        assert.deepEqual([...f.requests[0].bytes], [...new TextEncoder().encode(data)]);
        assert.deepEqual(f.typed, [true]);
        assert.equal(f.sink.editContext.text, data, 'the field keeps what was typed');
        f.event('compositionend', { data });
        assert.equal(f.requests.length, 1, 'a second end writes nothing');
        ecType(f, 'x');
        assert.deepEqual(texts(f), [data, 'x']);
        assert.equal(f.sink.editContext.text, data + 'x');
        assert.deepEqual(f.reports, []);
        sequences++;
    }
// A composition the page gives up is not written, which is said once unless the person's Escape
// ended it, and the field is emptied at its end. Text typed after it is new input.
for (const [disturb, said] of [
    [(f) => (f.sink.ownerDocument.hasFocus = () => false), true],
    [(f) => f.adapter.selectionChanged(), true],
    [(f) => f.replace(), true],
    [(f) => f.retire(), true],
    [(f) => (f.sink.ownerDocument.activeElement = null), true],
    [(f) => f.event('compositionstart'), false],
    [(f) => f.adapter.keydown({ isTrusted: true, key: 'Escape' }), false],
    [(f) => ecReplace(f, 0, 0, 'z', { isTrusted: false }), false],
]) {
    const f = fixture(true);
    ecType(f, 'ab');
    ecCompose(f, '日本');
    disturb(f);
    ecFinish(f);
    assert.deepEqual(texts(f), ['ab']);
    assert.equal(f.sink.editContext.text, '', `the field emptied at its end: ${disturb}`);
    assert.deepEqual(f.reports, said ? ['Input refused'] : [], `${disturb}`);
    sequences++;
}
// The person going elsewhere writes it first, once: what it took of the field's text is replaced,
// as at its own end, and the field is emptied then. A word the keyboard made it into afterwards is
// not written, which is said.
for (const [way, leave] of Object.entries(leavings))
    for (const last of [null, '日本語']) {
        const f = fixture(true);
        ecType(f, 'ab');
        ecCompose(f, '日本');
        leave(f);
        assert.deepEqual(texts(f), way === 'paste' ? ['ab', '日本', 'X'] : ['ab', '日本'], way);
        if (last) ecCompose(f, last);
        ecFinish(f);
        assert.equal(f.sink.editContext.text, '', `the field emptied at its end: ${way}`);
        assert.deepEqual(f.reports, last ? ['Input refused'] : [], way);
        ecType(f, 'c');
        assert.equal(texts(f).at(-1), 'c', 'typing goes on');
        assert.equal(f.requests.length, way === 'paste' ? 4 : 3, way);
        sequences++;
    }
// Composed while an edit lands, it goes to the continuation, before what follows it.
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    f.land(true);
    f.event('compositionstart');
    if (editContext) ecReplace(f, 0, 0, '日本');
    else f.event('compositionupdate', { data: '日本' });
    leavings.paste(f);
    f.event('compositionend', { data: '日本' });
    assert.deepEqual(f.forwarded, [
        ['text', '日本'],
        ['paste', 'X'],
    ]);
    assert.deepEqual([f.requests, f.reports], [[], []]);
    sequences++;
}
{
    // Given up, the keyboard typing on into its composition writes nothing until it ends; then
    // typing goes on.
    const f = fixture(true);
    ecCompose(f, 'x');
    f.adapter.keydown({ isTrusted: true, key: 'Escape' });
    ecCompose(f, 'xy');
    ecFinish(f);
    ecType(f, 'a');
    assert.deepEqual(texts(f), ['a']);
    assert.equal(f.sink.editContext.text, 'a');
    sequences++;
}
// An update out of step with the field, or not text, gives the composition up visibly; one ended
// on other text than its updates gave is refused visibly; and typing goes on.
for (const bad of [
    (f) => ecReplace(f, 1, 0, '日本'),
    (f) => ecReplace(f, 0, 9, '日本'),
    (f) => ecReplace(f, 2, 2, '\n'),
    (f) => ecReplace(f, 2, 3, '\ud800'),
    (f) => ecReplace(f, 2, 3, 'X'.repeat(65537)),
]) {
    const f = fixture(true);
    ecType(f, 'ab');
    ecCompose(f, '日');
    bad(f);
    ime(f).comp = null;
    f.event('compositionend', { data: '日' });
    assert.deepEqual(texts(f), ['ab']);
    assert.deepEqual(f.reports, ['Input refused']);
    assert.equal(f.sink.editContext.text, '');
    ecType(f, 'c');
    assert.deepEqual(texts(f), ['ab', 'c'], 'typing goes on');
    sequences++;
}
for (const end of [{ isTrusted: false, data: '日本' }, { data: '' }, { data: '別' }]) {
    const f = fixture(true);
    ecCompose(f, '日本');
    ime(f).comp = null;
    f.event('compositionend', end);
    assert.equal(f.requests.length, 0);
    ecType(f, 'c');
    assert.deepEqual(texts(f), ['c'], 'typing goes on');
    sequences++;
}
{
    // An end with no update gave nothing to write.
    const f = fixture(true);
    f.event('compositionstart');
    f.event('compositionend', { data: '日本' });
    assert.equal(f.requests.length, 0);
    sequences++;
}
{
    const f = fixture(true);
    f.event('compositionstart', { isTrusted: false });
    f.event('compositionend', { data: '日本' });
    assert.equal(f.requests.length, 0);
    sequences++;
}
// A phone keyboard's space in each order: committed with the word, inside the composition before
// it ends, before the word is sent again whole, with no composition, after an autocorrection.
for (const [name, keys, expected, field] of [
    [
        'word then space',
        (f) => {
            ecCompose(f, 'wo');
            ecCommit(f, 'word');
            ecType(f, ' ');
        },
        ['word', ' '],
        'word ',
    ],
    [
        'space before the end',
        (f) => {
            ecCompose(f, 'word');
            ecReplace(f, 4, 4, ' ');
            ecFinish(f);
        },
        ['word '],
        'word ',
    ],
    [
        'space, then the word sent again',
        (f) => {
            ecCompose(f, 'word');
            ecReplace(f, 4, 4, ' ');
            ecCommit(f, 'word');
        },
        ['word '],
        'word ',
    ],
    ['space alone', (f) => ecType(f, ' '), [' '], ' '],
    [
        'autocorrection on space',
        (f) => {
            ecCompose(f, 'teh');
            ecCommit(f, 'the');
            ecType(f, ' ');
        },
        ['the', ' '],
        'the ',
    ],
]) {
    const f = fixture(true);
    keys(f);
    ecType(f, 'x');
    assert.deepEqual(texts(f), [...expected, 'x'], name);
    assert.equal(f.sink.editContext.text, field + 'x', name);
    assert.deepEqual(f.reports, [], name);
    sequences++;
}
// The keyboard's deletions and corrections in the field are the page's Backspaces, one per
// grapheme, then the text it differs by, typed once the Backspaces land.
{
    const f = fixture(true);
    ecType(f, 'Hello é ');
    ecDelete(f, 1);
    assert.deepEqual(f.removes, [[false, false]]);
    ecDelete(f, 2);
    assert.deepEqual(f.removes.length, 2, 'one grapheme, one Backspace');
    ecDelete(f, 2);
    assert.equal(f.removes.length, 4);
    assert.equal(f.sink.editContext.text, 'Hell');
    ecRecompose(f, 0, 4);
    ecCompose(f, 'Help');
    ecCommit(f, 'Help');
    assert.equal(f.removes.length, 5, 'only what differs');
    assert.deepEqual(f.forwarded, [['text', 'p']]);
    assert.equal(f.sink.editContext.text, 'Help');
    ecRecompose(f, 0, 4);
    ecCompose(f, '');
    ecFinish(f);
    assert.equal(f.removes.length, 9);
    assert.equal(f.sink.editContext.text, '');
    assert.deepEqual(f.reports, []);
    sequences++;
}
// The page's own Backspace (an Android keyboard's `beforeinput`) leaves the field what the page
// shows: a grapheme gone; a word gone, a caret moved or the field left empties it.
{
    const f = fixture(true);
    ecType(f, 'ab👩‍👩‍👧‍👦');
    f.event('beforeinput', { inputType: 'deleteContentBackward' });
    assert.equal(f.sink.editContext.text, 'ab');
    const bind = f.unbind();
    f.event('beforeinput', { inputType: 'deleteContentBackward' });
    assert.equal(f.sink.editContext.text, 'a', 'a Backspace while an edit lands');
    bind();
    f.event('beforeinput', { inputType: 'deleteWordBackward' });
    assert.equal(f.sink.editContext.text, '');
    ecType(f, 'cd');
    f.event('blur');
    assert.equal(f.sink.editContext.text, '', 'the field left');
    ecType(f, 'e');
    f.adapter.keydown({ isTrusted: true, key: 'ArrowLeft' });
    assert.equal(f.sink.editContext.text, '');
    ecType(f, 'f');
    f.adapter.keydown({ isTrusted: true, key: 'g' });
    assert.equal(f.sink.editContext.text, 'f', 'a character key types into the field');
    f.adapter.moved();
    assert.equal(f.sink.editContext.text, '');
    assert.deepEqual(texts(f), ['ab👩‍👩‍👧‍👦', 'cd', 'e', 'f']);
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
// So is a word composed in the textarea whose caret goes before its final text comes, and a paste
// with no caret; one amid a composition follows its word, and one after a finished word, with no
// key between, is written.
const pasted = (f) => f.event('paste', { clipboardData: { getData: () => 'X' } });
{
    const f = fixture();
    f.event('compositionstart');
    f.event('compositionend', { data: '日本' });
    f.retire();
    finalInput(f);
    assert.deepEqual([f.requests, f.reports], [[], ['Input refused']]);
}
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    f.unbind();
    pasted(f);
    assert.deepEqual([f.requests, f.reports], [[], ['Paste refused']]);
}
{
    const f = fixture(true);
    ecCompose(f, '日本');
    pasted(f);
    ecFinish(f);
    assert.deepEqual([texts(f), f.reports], [['日本', 'X'], []]);
}
{
    const f = fixture(true);
    ecCompose(f, '日本');
    ecCommit(f, '日本');
    pasted(f);
    assert.deepEqual([texts(f), f.reports], [['日本', 'X'], []]);
}
console.log('native input refusal: typed text no current caret takes is reported, not dropped');

// Typed text names the session's typing run, as an EditContext insertion and the textarea's
// `insertText` alike (EDITOR_APP "Typing and Undo"); a composition's commit does not.
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    if (editContext) f.event('textupdate', { text: 'a', updateRangeStart: 0, updateRangeEnd: 0 });
    else f.event('beforeinput', { inputType: 'insertText', data: 'a' });
    assert.deepEqual(f.typed, [true], `typed text names its run (EditContext ${editContext})`);
}
console.log('native input typing: typed text names its run, in a textarea and an EditContext');

// One keyboard owner (EDITOR_APP "One keyboard owner"): while an edit lands, the field keeps the
// keyboard and what is typed goes to the continuation (`forward`), never to a stale selection and
// never lost: typed text and a paste, and a composition begun meanwhile or spanning the next
// publication's adoption, whose word is forwarded once, at its commit.
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    f.land(true);
    if (editContext) ecType(f, 'a');
    else f.event('beforeinput', { inputType: 'insertText', data: 'a' });
    f.event('paste', { clipboardData: { getData: () => 'river\r\n' } });
    assert.deepEqual(f.forwarded, [
        ['text', 'a'],
        ['paste', 'river\r\n'],
    ]);
    assert.equal(f.requests.length + f.reports.length, 0, 'nothing sent at a stale caret');
}
// An Android keyboard's word: keydown 229, the word composed letter by letter, replaced whole by
// its correction, committed; begun while an edit lands, or before the next page is adopted.
const androidWord = (f, editContext, letters, word) => {
    f.adapter.keydown({ isTrusted: true, key: 'Unidentified', keyCode: 229 });
    if (!editContext) f.event('compositionstart');
    for (const data of [...letters, word]) {
        f.adapter.keydown({
            isTrusted: true,
            key: 'Unidentified',
            keyCode: 229,
            isComposing: true,
        });
        if (editContext) ecCompose(f, data);
        else {
            f.event('compositionupdate', { data });
            f.event('beforeinput', {
                inputType: 'insertCompositionText',
                isComposing: true,
                cancelable: false,
                data,
            });
        }
    }
    if (editContext) ecCommit(f, word);
    else {
        f.event('compositionend', { data: word });
        finalInput(f, word);
    }
};
for (const editContext of [false, true])
    for (const when of ['landing', 'adopted']) {
        const f = fixture(editContext);
        if (when === 'landing') f.land(true);
        androidWordMidway(f, editContext, ['w', 'wr', 'wro', 'wrol', 'wrold'], 'world');
        assert.deepEqual(f.forwarded, [['text', 'world']], `${when}: forwarded once`);
        assert.equal(f.requests.length, 0, `${when}: never sent at the old selection`);
    }
// The edit lands and the next page is shown midway through the word: the same field, a new
// selection; the word's corrected whole is committed once.
function androidWordMidway(f, editContext, letters, word) {
    f.adapter.keydown({ isTrusted: true, key: 'Unidentified', keyCode: 229 });
    if (!editContext) f.event('compositionstart');
    letters.forEach((data, i) => {
        if (i === 2) {
            f.land(false);
            f.adopt();
            f.adapter.selectionChanged();
        }
        if (editContext) ecCompose(f, data);
        else {
            f.event('compositionupdate', { data });
            f.event('beforeinput', {
                inputType: 'insertCompositionText',
                isComposing: true,
                cancelable: false,
                data,
            });
        }
    });
    if (editContext) ecCommit(f, word);
    else {
        f.event('compositionupdate', { data: word });
        f.event('compositionend', { data: word });
        finalInput(f, word);
    }
}
// Not landing and not adopted: the word is the page's own, sent at its selection; a key named
// 229 after the commit begins new input, so the space typed next is sent too.
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    androidWord(f, editContext, ['w', 'wo'], 'world');
    f.adapter.keydown({ isTrusted: true, key: 'Unidentified', keyCode: 229 });
    if (editContext) ecType(f, ' ');
    else f.event('beforeinput', { inputType: 'insertText', data: ' ' });
    assert.deepEqual(
        f.requests.map((r) => r.text),
        ['world', ' '],
        `the word, then the space (EditContext ${editContext})`,
    );
    assert.deepEqual(f.forwarded, []);
}
// The next publication shown begins new input, as its own adapter once did: text typed after an
// edit lands, with no key the adapter sees between (an Android keyboard names none), is sent.
for (const editContext of [false, true]) {
    const f = fixture(editContext);
    const typeText = (data) =>
        editContext ? ecType(f, data) : f.event('beforeinput', { inputType: 'insertText', data });
    typeText('a');
    f.adopt();
    f.adapter.selectionChanged();
    typeText('b');
    assert.deepEqual(
        f.requests.map((r) => r.text),
        ['a', 'b'],
        `the next publication's text is sent (EditContext ${editContext})`,
    );
}
console.log(
    'native input keyboard owner: typed text, a paste and a composition spanning an edit go to the continuation',
);
