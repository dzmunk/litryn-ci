import assert from 'node:assert/strict';

export const serializationPrefix = 'LITRYN_SERIALIZATION ';
export function serializationRecord(line) {
    assert(line.startsWith(serializationPrefix) && line.length < 1024);
    const r = JSON.parse(line.slice(serializationPrefix.length));
    assert.equal(r.schema, 1);
    assert.equal(r.unit, 'us');
    assert(['process-cpu', 'emscripten-elapsed'].includes(r.clock));
    for (const key of [
        'request',
        'document',
        'sequence',
        'requestRevision',
        'revision',
        'publication',
        'sourceId',
    ])
        assert.match(r[key], /^(0|[1-9][0-9]*)$/);
    assert(Number.isInteger(r.entered) && r.entered >= 0 && r.entered <= 63);
    assert(Number.isInteger(r.valid) && (r.valid & ~r.entered) === 0);
    assert.equal(r.svgUs.length, 4);
    assert(Number.isInteger(r.svgEntered) && r.svgEntered >= 0 && r.svgEntered <= 15);
    assert(Number.isInteger(r.svgValid) && (r.svgValid & ~r.svgEntered) === 0);
    for (const v of r.svgUs) assert(Number.isSafeInteger(v) && v >= 0);
    for (let i = 0; i < 4; i++) if (!(r.svgValid & (1 << i))) assert.equal(r.svgUs[i], 0);
    assert.equal(r.us.length, 6);
    assert.equal(r.bytes.length, 4);
    for (const v of [...r.us, ...r.bytes, r.parentUs, r.result])
        assert(Number.isSafeInteger(v) && v >= 0);
    for (let i = 0; i < 6; i++) if (!(r.valid & (1 << i))) assert.equal(r.us[i], 0);
    return r;
}
export function currentSerialization(records, expected, route, parentUs) {
    assert(records.length > 0 && records.length <= 256);
    const matches = records.filter(
        (r) =>
            r.document === expected.document &&
            r.revision === expected.revision &&
            r.publication === expected.artifact.publication,
    );
    assert.equal(matches.length, 1, 'Exactly one current presentation observation');
    const r = matches[0];
    assert.equal(typeof expected.previousPublication, 'string');
    assert.notEqual(
        r.publication,
        expected.previousPublication,
        'No-render/cache hit is not a new execution',
    );
    assert.equal(r.clock, route === 'native' ? 'process-cpu' : 'emscripten-elapsed');
    assert.equal(r.op, 19);
    assert.equal(r.sequence, '0');
    assert.equal(r.result, 0);
    // Publication serialization: packet, SVG, parts, HTML and temporaries. The
    // source was copied once at composition and is not re-entered.
    assert.equal(r.entered, 62);
    assert.equal(r.valid, 62);
    assert.equal(r.requestRevision, r.revision);
    assert.equal(r.parentUs, parentUs);
    assert.equal(r.sections, true);
    // The publication SVG backend's four stages are each observed, within its interval.
    assert.equal(r.svgEntered, 15);
    assert.equal(r.svgValid & ~r.svgEntered, 0);
    assert(r.svgUs.reduce((a, b) => a + b, 0) <= r.us[2]);
    assert(r.sourceId !== '0' && r.publication !== '0');
    assert(r.us.reduce((a, b) => a + b, 0) <= r.parentUs, 'Nonoverlapping intervals within slot');
    return r;
}
