// Test-only synchronous call observations. Original return/Promise identity,
// receiver, exceptions and production await boundaries remain unchanged.
import assert from 'node:assert/strict';
export function installAdoptionObservation() {
    const w = document.querySelector('#native-frame').contentWindow;
    const records = [];
    let active = null,
        overflow = false;
    const wrap = (owner, name, label = name) => {
        const original = owner[name];
        owner[name] = function (...args) {
            const record = active;
            if (!record || record.outcome !== 'entered') return Reflect.apply(original, this, args);
            const start = w.performance.now();
            const value = (record.calls[label] ||= { count: 0, ms: 0, failures: 0 });
            value.count++;
            try {
                return Reflect.apply(original, this, args);
            } catch (error) {
                value.failures++;
                throw error;
            } finally {
                value.ms += w.performance.now() - start;
            }
        };
    };
    for (const name of [
        'litrynPaintParts',
        'litrynPaintResources',
        'litrynVisualPaint',
        'litrynVisualEqual',
        'litrynGlyphCanvas',
        'litrynGlyphPlan',
        'litrynDecodePacket',
    ])
        wrap(w, name);
    wrap(w.JSON, 'parse', 'snapshotParse');
    wrap(w.DOMParser.prototype, 'parseFromString', 'domParse');
    const mark = w.performance.mark;
    w.performance.mark = function (...args) {
        const result = Reflect.apply(mark, this, args);
        if (active && active.outcome === 'entered' && args[0].startsWith('litryn-')) {
            if (active.marks.length >= 16) {
                overflow = true;
                return result;
            }
            active.marks.push({ name: args[0], ms: result.startTime });
            if (args[0] === 'litryn-install-adopted') active.outcome = 'committed';
        }
        return result;
    };
    const installation = w.litrynPreviewInstallation;
    w.litrynPreviewInstallation = Object.freeze({
        ...installation,
        stage(...args) {
            if (records.length >= 64) {
                overflow = true;
                active = null;
                return Reflect.apply(installation.stage, this, args);
            }
            const { document, revision, publication, generation } = args[2];
            active = {
                document,
                revision,
                publication,
                generation,
                outcome: 'entered',
                timeOrigin: w.performance.timeOrigin,
                unit: 'ms',
                calls: {},
                marks: [],
            };
            records.push(active);
            return Reflect.apply(installation.stage, this, args);
        },
        cancel(...args) {
            const result = Reflect.apply(installation.cancel, this, args);
            if (active?.outcome === 'entered') active.outcome = 'cancelled';
            return result;
        },
    });
    window.litrynInstallationObservations = [];
    window.adoptionObservation = {
        reset() {
            records.length = 0;
            active = null;
            overflow = false;
            window.litrynInstallationObservations = [];
        },
        read() {
            return {
                frames: records,
                installations: window.litrynInstallationObservations,
                overflow,
            };
        },
    };
}
export function currentAdoption(records, expected) {
    assert.notEqual(
        records.overflow,
        true,
        'Truncated observation refuses measurement, not product work',
    );
    const match = (r) =>
        ['document', 'revision'].every((k) => r[k] === expected[k]) &&
        ['publication', 'generation'].every((k) => r[k] === expected.artifact[k]);
    const top = records.installations.filter(match),
        frames = records.frames.filter(match);
    assert.equal(top.length, 1, 'Exactly one installation association');
    assert.equal(frames.length, 1, 'Exactly one frame association');
    const t = top[0],
        f = frames[0];
    assert.equal(t.outcome, 'current');
    assert.equal(f.outcome, 'committed');
    let prior = -Infinity;
    for (const name of [
        'start',
        'entered',
        'transferred',
        'staged',
        'commitStarted',
        'committed',
        'adopted',
        'selectionFinished',
        'finished',
    ]) {
        assert(
            Number.isFinite(t[name]) && t[name] >= prior,
            'Complete ordered top boundary ' + name,
        );
        prior = t[name];
    }
    assert.equal(f.unit, 'ms');
    assert(Number.isFinite(f.timeOrigin));
    const required = [
        'litryn-install-start',
        'litryn-install-sections',
        'litryn-install-keys',
        'litryn-install-html',
        'litryn-preview-start',
        'litryn-preview-snapshot',
        'litryn-geometry-wasm',
        'litryn-geometry-bytes',
        'litryn-geometry-owner',
        'litryn-geometry-pages',
        'litryn-preview-ready',
        'litryn-install-adopted',
    ];
    prior = -Infinity;
    for (const name of required) {
        const marks = f.marks.filter((m) => m.name === name);
        assert.equal(marks.length, 1, name);
        assert(Number.isFinite(marks[0].ms) && marks[0].ms >= prior, name);
        prior = marks[0].ms;
    }
    for (const value of Object.values(f.calls)) {
        assert(Number.isInteger(value.count) && value.count > 0);
        assert(Number.isFinite(value.ms) && value.ms >= 0);
        assert.equal(value.failures, 0);
    }
    for (const name of ['snapshotParse', 'litrynVisualPaint', 'domParse', 'litrynDecodePacket'])
        assert(f.calls[name]?.count > 0, name);
    return { installation: t, frame: f };
}
