// Test-only observations of real owners. No admission decisions or synthetic ready state.
import assert from 'node:assert/strict';

export const queueFields = [
    'busy',
    'querying',
    'pendingCommands',
    'pendingBytes',
    'visualPending',
    'installing',
    'draining',
    'preparing',
    'wantedRender',
    'scheduled',
];

export function endpoints(o, expected) {
    const same = (a, b) => typeof a === 'string' && a === b;
    const acknowledged =
        same(o.document, expected.document) &&
        same(o.revision, expected.revision) &&
        o.model === expected.source;
    const publication =
        acknowledged &&
        o.active === true &&
        same(o.identity?.revision, expected.revision) &&
        same(o.identity?.publication, expected.artifact?.publication) &&
        same(o.identity?.generation, expected.artifact?.generation);
    const authority =
        publication &&
        same(o.command?.[0], expected.document) &&
        same(o.command?.[2], expected.revision) &&
        same(o.command?.[4], expected.artifact?.publication) &&
        same(o.command?.[5], expected.artifact?.generation);
    return {
        acknowledged,
        publication,
        usable: authority && !!o.selection && o.caret === true,
        drained: queueFields.every(
            (k) =>
                o.queue?.[k] ===
                (['pendingCommands', 'pendingBytes', 'visualPending'].includes(k) ? 0 : false),
        ),
    };
}

// Evaluated in the top Window. All timestamps use that Window's clock; iframe
// marks remain raw and retain their own timeOrigin. No Worker clock subtraction.
export function observe() {
    const d = JSON.parse(document.querySelector('#diagnostics').textContent);
    const f = document.querySelector('#native-frame'),
        p = f?.contentWindow?.litrynPreview;
    const caret = f?.contentDocument?.querySelector('[data-native-edit=caret]');
    return {
        at: performance.now(),
        timeOrigin: performance.timeOrigin,
        document: d.document,
        revision: d.revision,
        queue: d.queue,
        model: document.querySelector('.cm-content')?.cmTile?.root?.view.state.doc.toString(),
        identity: p?.identity,
        active: p?.isActive() === true,
        selection: p?.selectionState().nativeSelection,
        command: p?.commandSelection(p.publication),
        caret: !!caret && caret.getBoundingClientRect().height > 0,
        viewport: {
            focused: document.hasFocus(),
            active: document.activeElement?.id,
            frameFocused: f?.contentDocument?.hasFocus(),
            frameActive: f?.contentDocument?.activeElement?.getAttribute('aria-label'),
            scrollX: f?.contentWindow?.scrollX,
            scrollY: f?.contentWindow?.scrollY,
            caret: caret?.getBoundingClientRect().toJSON(),
        },
        timing: d.timing,
        frameTimeOrigin: f?.contentWindow?.performance.timeOrigin,
    };
}

// Evaluated in the top Window. Arms one animation-frame predicate for the first
// presented frame with a usable native caret; records the identity it observed.
// The driver independently checks that identity against the settled owner.
export function armUsableFrame(armed) {
    const m = window.measurement;
    m.usable = null;
    m.usableArmed = armed;
    m.usableTicks = 0;
    m.usableDoc = undefined;
    const tick = (frameTime) => {
        const a = m.usableArmed,
            callbackAt = performance.now();
        if (a !== armed) return;
        if (++m.usableTicks > 4096) {
            m.usableArmed = null;
            m.usable = { overflow: true };
            return;
        }
        const f = document.querySelector('#native-frame'),
            p = f?.contentWindow?.litrynPreview,
            doc = document.querySelector('.cm-content')?.cmTile?.root?.view.state.doc;
        // A frame's probe stays cheap: the source is compared once per document state (states
        // are immutable), and only when its length matches.
        if (doc !== m.usableDoc) {
            m.usableDoc = doc;
            m.usableModel = !!doc && doc.length === a.source.length && doc.toString() === a.source;
        }
        const revealed =
            !a.reveal || m.secondary.some((r) => r.route === 'reveal' && r.start >= a.after);
        if (p?.isActive() === true && m.usableModel && revealed) {
            const id = p.identity,
                c = p.commandSelection(p.publication),
                caret = f.contentDocument?.querySelector('[data-native-edit=caret]');
            if (
                (a.reveal ? id.revision === a.revision : id.revision !== a.beforeRevision) &&
                c?.[0] === a.document &&
                c[2] === id.revision &&
                c[4] === id.publication &&
                c[5] === id.generation &&
                p.selectionState().nativeSelection &&
                caret &&
                caret.getBoundingClientRect().height > 0 &&
                // After typing, the typed character is painted too: the caret's page shows this
                // publication's glyph runs, drawn, so the caret never counts ahead of its text.
                (a.reveal ||
                    f.contentWindow.litrynPreviewInstallation?.painted(
                        p.publication,
                        Number(caret.closest('section[data-page]')?.dataset.page),
                        caret.getBoundingClientRect(),
                    ) === true)
            ) {
                const usable = {
                    at: performance.now(),
                    // The frame's own time, this callback's start, and (nested, after the
                    // endpoint) when the frame's style, layout and paint let the next task run.
                    frameTime,
                    callbackAt,
                    painted: null,
                    identity: {
                        document: c[0],
                        revision: id.revision,
                        publication: id.publication,
                        generation: id.generation,
                    },
                };
                m.usable = usable;
                const after = new MessageChannel();
                after.port1.onmessage = () => {
                    usable.painted = performance.now();
                    after.port1.close();
                };
                after.port2.postMessage(0);
                m.usableArmed = null;
                return;
            }
        }
        requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
}

const sameOwner = (a, b) =>
    !!a &&
    !!b &&
    ['document', 'revision', 'publication', 'generation'].every(
        (k) => typeof a[k] === 'string' && a[k] === b[k],
    );

// Consecutive top-window intervals ending at the usable frame. Their sum equals
// the usable latency by construction; anything ambiguous is reported unpartitioned.
export function visualPartition(sample, installations, usable, owner) {
    const commands = sample.telemetry.requests.filter((r) => r.route === 'command'),
        renders = sample.telemetry.requests.filter((r) => r.route === 'render'),
        matching = installations.filter((i) => sameOwner(i, owner));
    const reason =
        commands.length !== 1
            ? 'commands'
            : renders.length !== 1
              ? 'renders'
              : installations.length !== 1 || matching.length !== 1
                ? 'installations'
                : matching[0].outcome !== 'current'
                  ? 'outcome'
                  : null;
    if (reason) return { partitioned: false, reason };
    const c = commands[0],
        r = renders[0],
        i = matching[0];
    const bounds = [
        ['dispatch', sample.start],
        ['commit', c.start],
        ['schedule', c.end],
        ['layoutCapture', r.start],
        ['handoff', r.end],
        ['queue', i.start],
        ['transfer', i.entered],
        ['staging', i.transferred],
        ['commit', i.staged],
        ['adopt', i.committed],
        ['caret', i.adopted],
        [null, usable.at],
    ];
    for (let k = 1; k < bounds.length; k++)
        if (!Number.isFinite(bounds[k][1]) || bounds[k][1] < bounds[k - 1][1])
            return { partitioned: false, reason: 'order:' + (bounds[k][0] ?? 'usable') };
    const intervals = bounds
        .slice(0, -1)
        .map(([name, at], k) => ({ name, ms: bounds[k + 1][1] - at }));
    return {
        partitioned: true,
        intervals,
        nested: {
            commandCpuUs: c.commandCpuUs,
            renderCpuUs: r.usage?.cpuUs,
            renderServerTiming: r.serverTiming,
            phases: installationPhases(sample, usable),
            commitStartedAfterStagedMs: i.commitStarted - i.staged,
            secondary: sample.telemetry.secondary.filter(
                (s) => s.end >= sample.start && s.start <= usable.at,
            ),
        },
    };
}

// Where an installation's time goes, nested in the partition (never added to it), in ms: the
// host's account of the render and the transfer (`Server-Timing`), the transfer's own steps, the
// reader's marks from the installation's start, and the usable frame's layout and paint.
function installationPhases(sample, usable) {
    const frame = sample.observation?.timing?.frame,
        transfer = frame?.transfer,
        phases = {};
    const server = (text, prefix) => {
        for (const [, name, ms] of (text ?? '').matchAll(/([a-z]+);dur=([0-9.]+)/g))
            phases[prefix + name] = Number(ms);
    };
    server(sample.telemetry.requests.find((r) => r.route === 'render')?.serverTiming, 'render.');
    if (transfer) {
        server(transfer.serverTiming, 'transfer.');
        for (const key of ['headersMs', 'deltaMs', 'verificationMs', 'textDecodeMs'])
            if (Number.isFinite(transfer[key]))
                phases['transfer.' + key.slice(0, -2)] = transfer[key];
        phases['transfer.body'] = transfer.transferMs - transfer.headersMs - transfer.deltaMs;
    }
    const marks = frame?.readerMarks ?? [];
    const start = marks.find((m) => m.name === 'litryn-install-start')?.ms;
    let previous = start;
    if (start !== undefined)
        for (const mark of marks)
            if (mark.ms >= start && mark.name !== 'litryn-install-start') {
                phases['reader.' + mark.name.slice(7)] = mark.ms - previous;
                previous = mark.ms;
            }
    if (usable) {
        phases['frame.wait'] = usable.callbackAt - usable.frameTime;
        phases['frame.probe'] = usable.at - usable.callbackAt;
        if (Number.isFinite(usable.painted)) phases['frame.paint'] = usable.painted - usable.at;
    }
    return phases;
}

export function validateFrameEndpoints(sample, settled) {
    assert(sample.frameEndpoints, 'Frame endpoint record');
    const f = sample.frameEndpoints;
    if (f.usable) {
        assert(Number.isFinite(f.usable.at) && f.usable.at >= sample.start, 'usable frame time');
        assert(sameOwner(f.usable.identity, settled), 'Usable frame observed the settled owner');
    }
    if (f.partition?.partitioned) {
        const sum = f.partition.intervals.reduce((n, x) => n + x.ms, 0);
        assert(Math.abs(sum - (f.usable.at - sample.start)) < 1e-6, 'Partition telescopes');
        assert(f.partition.intervals.every((x) => x.ms >= 0));
    }
}

export function validateSamples(samples) {
    assert(samples.length > 0, 'Empty measurement run');
    for (const s of samples) {
        assert.equal(s.status, 'passed', 'Failed/unrun samples are not latency passes');
        assert.equal(s.unit, 'ms');
        assert.equal(s.clock, 'top-window-performance');
        for (const key of ['acknowledged', 'publication', 'usable', 'drained'])
            assert.equal(s.endpoints[key], true, key);
        assert(
            Object.values(endpoints(s.observation, s.expected)).every(Boolean),
            'Current exact owners',
        );
        for (const key of ['start', 'acknowledgedAt', 'publicationAt', 'usableAt', 'drainedAt'])
            assert(Number.isFinite(s[key]) && s[key] >= s.start, key);
        assert(s.publicationAt >= s.acknowledgedAt && s.usableAt >= s.publicationAt);
        assert.equal(s.sourceExact, true);
        assert.equal(s.markerUndo, true);
        assert(typeof s.expected.sequence === 'string' && /^\d+$/.test(s.expected.sequence));
        for (const k of ['document', 'revision', 'sequence'])
            assert.equal(s.receipt[k], s.expected[k], 'Acknowledged receipt ' + k);
    }
}

// Read-only cell geometry from the exact packet already admitted by the current
// reader. This is reflow observation, never an authority or glyph-paint oracle.
// Global target/line ordinals can shift when another story changes; preserve the
// story-relative target/line, logical range, native bounds and flags instead.
export function nativeReflow(snapshot, bytes) {
    const fail = (message) => {
        throw Error(message);
    };
    if (
        !ArrayBuffer.isView(bytes) ||
        Object.prototype.toString.call(bytes) !== '[object Uint8Array]' ||
        bytes.length < 136 ||
        bytes.length > 134217728
    )
        fail('Reflow packet bound');
    const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const n = (at) => {
        const x = v.getBigUint64(at, true);
        if (x > BigInt(Number.MAX_SAFE_INTEGER)) fail('Reflow index');
        return Number(x);
    };
    if (!bytes.subarray(0, 8).every((x, i) => x === [76, 78, 73, 16, 76, 69, 0, 0][i]))
        fail('Reflow packet version');
    const lines = n(72),
        boxes = 136 + n(64) * 64;
    const base = boxes + (n(128) ? lines * 56 : 0) + n(88) * 16 + n(96) * 104 + n(104) * 8;
    if (
        n(8) !== bytes.length ||
        base + n(120) * 96 !== bytes.length ||
        !Array.isArray(snapshot.stories) ||
        snapshot.stories.length > 128
    )
        fail('Reflow packet inventory');
    let target = 0;
    const stories = snapshot.stories.map((s) => {
        if (!Number.isSafeInteger(s.targets) || s.targets < 0) fail('Reflow story targets');
        const start = target;
        target += s.targets;
        return {
            id: s.id,
            start,
            end: target,
            cells: [],
            lines: new Map(),
            text: s.text,
            paragraphs: s.paragraphs.length,
        };
    });
    for (let i = 0; i < n(120); i++) {
        const at = base + i * 96,
            t = n(at),
            line = n(at + 16);
        const s = stories.find((s) => t >= s.start && t < s.end);
        if (!s || line >= lines) fail('Reflow cell owner');
        const box = n(128)
            ? Array.from({ length: 6 }, (_, k) =>
                  v.getBigUint64(boxes + line * 56 + k * 8, true).toString(),
              )
            : null;
        if (!s.lines.has(line)) s.lines.set(line, { box, cells: [] });
        const cell = [
            String(t - s.start),
            ...[8, 32, 40, 48, 56, 64, 72, 80].map((k) => v.getBigUint64(at + k, true).toString()),
        ];
        s.lines.get(line).cells.push(cell);
    }
    return stories.map((s) => {
        const lines = [...s.lines.entries()].sort((a, b) => a[0] - b[0]).map(([, l]) => l);
        // Complete-scene assembly prefixes reading order by preceding story line
        // counts. Compare the relative order of observed lines, not that global base.
        const orders = [...new Set(lines.filter((l) => l.box).map((l) => l.box[5]))].sort((a, b) =>
            BigInt(a) < BigInt(b) ? -1 : BigInt(a) > BigInt(b) ? 1 : 0,
        );
        return {
            id: s.id,
            text: s.text,
            paragraphs: s.paragraphs,
            observedCells: lines.reduce((sum, l) => sum + l.cells.length, 0),
            lines: lines.map((l) => ({
                ...l,
                box: l.box && [...l.box.slice(0, 5), String(orders.indexOf(l.box[5]))],
            })),
        };
    });
}
