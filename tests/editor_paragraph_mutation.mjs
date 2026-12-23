import assert from 'node:assert/strict';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { COMPOSITION_FIELD } from '../apps/editor/host/protocol_constants.mjs';
import { storySource } from './story_fixture.mjs';
// A name on the wire: its u64 byte length, then its bytes zero padded to a multiple of eight.
const nameBytes = (name) => {
    const bytes = Buffer.from(name);
    const b = Buffer.alloc(8 + Math.ceil(bytes.length / 8) * 8);
    b.writeBigUInt64BE(BigInt(bytes.length));
    bytes.copy(b, 8);
    return b;
};
const w = new EditorWorker(path.resolve(process.argv[2]), [
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${n}.ttf`),
    ),
]);
const paragraph = 'Alpha beta gamma. '.repeat(12).trimEnd();
const initial = storySource(
    String.raw`\style(basic,font-family:"Tinos",font-size:12pt,align:justify)
\document(style:basic)
\style(Body,hyphenate:true)
\style(Child,base:Body)
`,
    `${paragraph}\n\nAnother paragraph.`,
);
let revision = 1,
    sequence = 0,
    current = initial,
    scope;
const request = async (op, payload = Buffer.alloc(0), mutate = false, sourceFormat = 0) => {
    const r = await w.request(op, 1, mutate ? ++sequence : 0, revision, payload, 0, sourceFormat);
    revision = Number(r.revision);
    current = r.projection;
    return r;
};
const target = async () => {
    assert.equal((await request(6)).renderStatus, 0);
    const b = Buffer.alloc(120),
        at = current.indexOf('beta') + 2;
    b.writeBigUInt64BE(BigInt(at), 24);
    b.writeBigUInt64BE(BigInt(at), 32);
    const r = await request(13, b);
    assert.equal(r.status, 0);
    assert(r.reveal);
    const q = Buffer.alloc(80);
    r.reveal.forEach((v, i) => q.writeBigUInt64BE(BigInt(v), i * 8));
    const settings = await request(57, q);
    assert.equal(settings.status, 0);
    scope = settings.composition;
    assert.equal(scope.paragraphs, 1);
    assert.equal(scope.justify, true);
    return r.reveal;
};
// The hyphenate field's bit in the specified and mixed masks.
const hyphenate = 1 << COMPOSITION_FIELD.hyphenate;
const change = async (field, value, inherit = false) => {
    const tokens = await target(),
        b = Buffer.alloc(104);
    tokens.forEach((v, i) => b.writeBigUInt64BE(BigInt(v), i * 8));
    [field, Number(inherit), value].forEach((v, i) => b.writeBigUInt64BE(BigInt(v), 80 + i * 8));
    const beforeRevision = revision;
    const r = await request(56, b, true);
    assert.equal(r.status, 0, JSON.stringify(r));
    assert(r.committed);
    assert.deepEqual(r.postSelection, {
        from: current.indexOf('beta') + 2,
        to: current.indexOf('beta') + 2,
    });
    const staleQuery = await w.request(57, 1, 0, revision, b.subarray(0, 80));
    assert.notEqual(staleQuery.status, 0);
    assert.equal(staleQuery.source, r.source);
    const repeat = await w.request(56, 1, sequence, beforeRevision, b);
    assert(repeat.replayed);
    assert.equal(repeat.source, r.source);
    const changed = Buffer.from(b);
    changed.writeBigUInt64BE(BigInt(value + 1), 96);
    assert.notEqual((await w.request(56, 1, sequence, beforeRevision, changed)).status, 0);
    return r;
};
try {
    await w.request(1, 1, 0, 0, Buffer.from(initial));
    await request(8, Buffer.alloc(0), true);
    const page = await target();
    assert.equal(scope.scopes[0], 1);
    assert.equal(scope.scopes[1], 0);
    // A source caret reads the paragraph it maps to on the page: the same settings,
    // and the page's target named in the reply; a caret in markup maps to none, and refuses.
    const caret = (at) => {
        const b = Buffer.alloc(16);
        b.writeBigUInt64BE(BigInt(at));
        b.writeBigUInt64BE(BigInt(at), 8);
        return b;
    };
    const inText = await request(57, caret(current.indexOf('beta') + 2));
    assert.equal(inText.status, 0);
    assert.deepEqual(inText.reveal, page);
    assert.deepEqual(inText.composition, scope);
    assert.notEqual((await request(57, caret(current.indexOf('\\style') + 2))).status, 0);
    const backwards = Buffer.alloc(16);
    backwards.writeBigUInt64BE(5n);
    assert.notEqual((await request(57, backwards)).status, 0);
    const declared = await request(58, nameBytes('Body'));
    assert.equal(declared.status, 0);
    assert.equal(declared.composition.hyphenation, true);
    assert.equal(declared.composition.scopes[1], 3);
    assert(declared.composition.specified & hyphenate);
    const child = await request(58, nameBytes('Child'));
    assert.equal(child.status, 0);
    assert.equal(child.composition.hyphenation, true);
    assert.equal(child.composition.specified & hyphenate, 0);

    await change(COMPOSITION_FIELD.hyphenate, 0);
    assert.equal(
        current,
        initial.replace(
            paragraph + '\n',
            String.raw`\block(hyphenate: false){${paragraph}}` + '\n',
        ),
    );
    // Resetting the block's only option leaves an option-less paragraph scope, still a target;
    // setting it again writes the option alone, with no stray comma.
    const blocked = current;
    await change(COMPOSITION_FIELD.hyphenate, 0, true);
    assert.equal(current, blocked.replace('\\block(hyphenate: false){', '\\block{'));
    await change(COMPOSITION_FIELD.hyphenate, 0);
    assert.equal(current, blocked);
    await target();
    assert.equal(scope.scopes[1], 4);
    assert.equal(current.slice(scope.origins[1].from, scope.origins[1].to), 'false');
    const selection = Buffer.alloc(120);
    selection.writeBigUInt64BE(BigInt(current.indexOf('Alpha')), 24);
    selection.writeBigUInt64BE(BigInt(current.lastIndexOf('paragraph.') + 10), 32);
    const multi = await request(13, selection);
    assert.equal(multi.status, 0);
    assert(multi.reveal);
    const multiTarget = Buffer.alloc(80);
    multi.reveal.forEach((v, i) => multiTarget.writeBigUInt64BE(BigInt(v), i * 8));
    const mixed = await request(57, multiTarget);
    assert.equal(mixed.status, 0);
    assert.equal(mixed.composition.paragraphs, 2);
    // The block's false beside the default true: mixed values, from mixed scopes.
    assert.equal(mixed.composition.mixed & hyphenate, hyphenate);
    assert.equal(mixed.composition.scopeMixed & hyphenate, hyphenate);
    const multiChange = Buffer.concat([multiTarget, Buffer.alloc(24)]);
    multiChange.writeBigUInt64BE(BigInt(COMPOSITION_FIELD['word-spacing']), 80);
    multiChange.writeBigUInt64BE(1n, 96);
    const refused = await request(56, multiChange, true);
    assert.notEqual(refused.status, 0);
    assert.equal(refused.projection, current);
    let first = current;
    await change(COMPOSITION_FIELD['scoring.auto-hyphen-penalty'], 20000);
    assert.match(current, /auto-hyphen-penalty:\s*20000/);
    // Resetting a record's last part removes the record with it.
    await change(COMPOSITION_FIELD['scoring.auto-hyphen-penalty'], 0, true);
    assert.equal(current, first);
    const tokens = await target(),
        b = Buffer.alloc(80);
    tokens.forEach((v, i) => b.writeBigUInt64BE(BigInt(v), i * 8));
    const styled = await request(33, Buffer.concat([b, nameBytes('Body')]), true);
    assert.equal(styled.status, 0);
    assert(styled.committed);
    assert.equal(current, first.replace('\\block(', '\\block(Body, '));
    await change(COMPOSITION_FIELD.hyphenate, 0, true);
    assert(current.includes('\\block(Body){'));
    for (let i = 0; i < 7; i++) assert.equal((await request(4, Buffer.alloc(0), true)).status, 0);
    assert.equal(current, initial);
    for (const [preset, name] of ['BookBody', 'NarrowColumn', 'DisplayHeading'].entries()) {
        // STYLE_CREATE: the id, then which values are written (font-size), four exact inch
        // lengths, six counts, the composition fields' count and the language's length, then
        // (field, value) pairs: justification but for the display style, then an automatic
        // hyphen's penalty, one neither alignment's default so the style writes it.
        const words = Buffer.alloc(136 + 32);
        words.writeBigUInt64BE(1n, 0);
        words.writeBigUInt64BE(1n, 8);
        words.writeBigUInt64BE(BigInt(2 + preset), 16);
        for (const at of [32, 48, 64]) words.writeBigUInt64BE(1n, at);
        words.writeBigUInt64BE(2n, 120);
        words.writeBigUInt64BE(BigInt(COMPOSITION_FIELD.align), 136);
        words.writeBigUInt64BE(preset === 2 ? 0n : 1n, 144);
        words.writeBigUInt64BE(BigInt(COMPOSITION_FIELD['scoring.auto-hyphen-penalty']), 152);
        words.writeBigUInt64BE(40n, 160);
        const b = Buffer.concat([nameBytes(name), words]);
        const before = current,
            oldRevision = revision;
        const format = preset === 1 ? 1 : 0;
        const created = await request(59, b, true, format);
        assert.equal(created.status, 0);
        assert(created.committed);
        assert(
            current.includes(
                format ? `\\style(${name},font-size:` : `\\style(\n  ${name},\n  font-size: `,
            ),
        );
        assert(current.includes(format ? 'auto-hyphen-penalty:40' : 'auto-hyphen-penalty: 40'));
        assert(!current.includes('tracking-cost'));
        const repeated = await w.request(59, 1, sequence, oldRevision, b, 0, format);
        assert(repeated.replayed);
        assert.equal(repeated.source, created.source);
        const changedValue = Buffer.from(b);
        changedValue.writeBigUInt64BE(51n, changedValue.length - 8);
        const changedStyle = await w.request(59, 1, sequence, oldRevision, changedValue, 0, format);
        assert.notEqual(changedStyle.status, 0, 'changed-payload duplicate value refuses');
        assert.equal(changedStyle.source, created.source);
        const changedFormat = await w.request(59, 1, sequence, oldRevision, b, 0, 1 - format);
        assert.notEqual(changedFormat.status, 0, 'changed-payload duplicate format refuses');
        assert.equal(changedFormat.source, created.source);
        const duplicate = await request(59, b, true, format);
        assert.notEqual(duplicate.status, 0);
        assert.equal(duplicate.source, created.source);
        const settings = await request(58, nameBytes(name));
        assert.equal(settings.status, 0);
        assert.equal(settings.composition.outcome, 0);
        assert.equal(settings.composition.justify, preset !== 2);
        assert.equal((await request(6)).renderStatus, 0);
        assert.equal((await request(4, Buffer.alloc(0), true)).status, 0);
        assert.equal(current, before);
    }
    // Operation 95, a paragraph's own fields: the target, the action (0 set, 1 clear, 2 into
    // its style, 3 into a new style), what a set writes (1 a text property, 2 a paragraph field,
    // 3 a box option) and which box option, a 40-byte style-paragraph tail (field, inherit,
    // choice, inches), a new style's name, then a box option's value.
    const fieldsPayload = (
        tokens,
        action,
        what = 0,
        option = 0,
        tail = [],
        name = '',
        text = '',
    ) => {
        // The target's ten words, action, what, option and the 40-byte tail, then the new
        // style's name and the text.
        const b = Buffer.alloc(144);
        tokens.forEach((v, i) => b.writeBigUInt64BE(BigInt(v), i * 8));
        [action, what, option, ...tail].forEach((v, i) =>
            b.writeBigUInt64BE(BigInt(v), 80 + 8 * i),
        );
        return Buffer.concat([b, nameBytes(name), Buffer.from(text)]);
    };
    // Compact declarations are asked only of an operation that writes them: Undo (4) refuses.
    assert.notEqual((await request(4, Buffer.alloc(0), true, 1)).status, 0);
    const fields = async (...args) => {
        const r = await request(95, fieldsPayload(await target(), ...args), true, 1);
        assert.equal(r.status, 0, JSON.stringify(r));
        assert(r.committed);
        return r;
    };
    const keepTogether = [28, 0, 1, 0, 1];
    await fields(0, 2, 0, keepTogether);
    assert.equal(
        current,
        initial.replace(
            paragraph + '\n',
            String.raw`\block(keep-together:true){${paragraph}}` + '\n',
        ),
    );
    const beforeNew = revision;
    const lead = fieldsPayload(await target(), 3, 0, 0, [], 'Lead');
    const created = await request(95, lead, true, 1);
    assert(created.committed);
    assert(current.includes(String.raw`\block(Lead){${paragraph}}`));
    assert(current.includes(String.raw`\style(Lead,keep-together:true)`));
    assert((await w.request(95, 1, sequence, beforeNew, lead, 0, 1)).replayed);
    const renamed = Buffer.from(lead);
    renamed.write('Lede', 152); // The name's bytes, after its length.
    assert.notEqual((await w.request(95, 1, sequence, beforeNew, renamed, 0, 1)).status, 0);
    // A box option set, then moved into the paragraph's style with the style's own.
    await fields(0, 3, 2, [], '', '4');
    assert(current.includes(String.raw`\block(Lead,inset:4pt){${paragraph}}`));
    await fields(2);
    assert(current.includes(String.raw`\block(Lead){${paragraph}}`));
    assert(current.includes(String.raw`\style(Lead,keep-together:true,inset:4pt)`));
    // Malformed: an unknown action, a clear naming what it sets, a new style without a name.
    for (const bad of [
        fieldsPayload(await target(), 4),
        fieldsPayload(await target(), 1, 2, 0, keepTogether),
        fieldsPayload(await target(), 3),
    ]) {
        const before = current;
        assert.notEqual((await request(95, bad, true, 1)).status, 0);
        assert.equal(current, before);
    }
    for (let i = 0; i < 4; i++) assert.equal((await request(4, Buffer.alloc(0), true)).status, 0);
    assert.equal(current, initial);
    console.log(
        'PASS paragraph caret mutations: exact bytes, local set/reset, named style, own fields into a style or a new one, replay, changed payload and shared Undo',
    );
} finally {
    w.close();
}
