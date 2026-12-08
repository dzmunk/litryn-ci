import assert from 'node:assert/strict';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { storySource } from './story_fixture.mjs';
const w = new EditorWorker(path.resolve(process.argv[2]), [
    '--evaluate',
    'Tinos',
    ...['Regular', 'Bold', 'Italic', 'BoldItalic'].map((n) =>
        path.resolve(`tests/fonts/tinos/Tinos-${n}.ttf`),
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
    await target();
    assert.equal(scope.scopes[1], 1);
    assert.equal(scope.scopes[2], 0);
    const styleQuery = Buffer.alloc(64);
    styleQuery.write('Body');
    const declared = await request(58, styleQuery);
    assert.equal(declared.status, 0);
    assert.equal(declared.composition.hyphenation, true);
    assert.equal(declared.composition.scopes[2], 3);
    assert(declared.composition.specified & 4);
    const childQuery = Buffer.alloc(64);
    childQuery.write('Child');
    const child = await request(58, childQuery);
    assert.equal(child.status, 0);
    assert.equal(child.composition.hyphenation, true);
    assert.equal(child.composition.specified & 4, 0);

    await change(2, 0);
    assert.equal(
        current,
        initial.replace(paragraph + '\n', String.raw`\block(hyphenate:false){${paragraph}` + '\n}'),
    );
    // Resetting the block's only option leaves an option-less paragraph scope, still a target;
    // setting it again writes the option alone, with no stray comma.
    const blocked = current;
    await change(2, 0, true);
    assert.equal(current, blocked.replace('\\block(hyphenate:false){', '\\block{'));
    await change(2, 0);
    assert.equal(current, blocked);
    await target();
    assert.equal(scope.scopes[2], 4);
    assert.equal(current.slice(scope.origins[2].from, scope.origins[2].to), 'false');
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
    assert.equal(mixed.composition.mixed & 4, 0);
    assert.equal(mixed.composition.scopeMixed & 4, 4);
    const multiChange = Buffer.concat([multiTarget, Buffer.alloc(24)]);
    multiChange.writeBigUInt64BE(3n, 80);
    multiChange.writeBigUInt64BE(1n, 96);
    const refused = await request(56, multiChange, true);
    assert.notEqual(refused.status, 0);
    assert.equal(refused.projection, current);
    let first = current;
    await change(18, 20000); // auto-hyphen-penalty
    assert.match(current, /auto-hyphen-penalty:\s*20000/);
    await change(18, 0, true);
    assert.equal(current, first.replace('\\block(hyphenate', '\\block(scoring:(),hyphenate'));
    first = current;
    const tokens = await target(),
        b = Buffer.alloc(144);
    tokens.forEach((v, i) => b.writeBigUInt64BE(BigInt(v), i * 8));
    b.write('Body', 80);
    const styled = await request(33, b, true);
    assert.equal(styled.status, 0);
    assert(styled.committed);
    assert.equal(current, first.replace('\\block(', '\\block(Body,'));
    await change(2, 0, true);
    assert(current.includes('\\block(Body,scoring:()){'));
    for (let i = 0; i < 7; i++) assert.equal((await request(4, Buffer.alloc(0), true)).status, 0);
    assert.equal(current, initial);
    for (const [preset, name] of ['BookBody', 'NarrowColumn', 'DisplayHeading'].entries()) {
        const b = Buffer.alloc(72);
        b.write(name);
        b.writeBigUInt64BE(BigInt(preset), 64);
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
        assert(current.includes(format ? 'objective:fit-first' : 'objective: fit-first'));
        assert(current.includes(format ? 'auto-hyphen-penalty:' : 'auto-hyphen-penalty: '));
        assert(!current.includes('tracking-cost'));
        const repeated = await w.request(59, 1, sequence, oldRevision, b, 0, format);
        assert(repeated.replayed);
        assert.equal(repeated.source, created.source);
        const changedFormat = await w.request(59, 1, sequence, oldRevision, b, 0, 1 - format);
        assert.notEqual(changedFormat.status, 0, 'changed-payload duplicate format refuses');
        assert.equal(changedFormat.source, created.source);
        const duplicate = await request(59, b, true, format);
        assert.notEqual(duplicate.status, 0);
        assert.equal(duplicate.source, created.source);
        const q = Buffer.alloc(64);
        q.write(name);
        const settings = await request(58, q);
        assert.equal(settings.status, 0);
        assert.equal(settings.composition.outcome, 0);
        assert.equal(settings.composition.justify, preset !== 2);
        assert.equal((await request(6)).renderStatus, 0);
        assert.equal((await request(4, Buffer.alloc(0), true)).status, 0);
        assert.equal(current, before);
    }
    console.log(
        'PASS paragraph caret mutations: exact bytes, local set/reset, named style, replay, changed payload and shared Undo',
    );
} finally {
    w.close();
}
