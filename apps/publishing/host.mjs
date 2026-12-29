// A deliberately small second client. No primary-editor controllers or geometry
// reconstruction: native checked source/frame commands and canonical queries only.
import { createBrowserPublishing, nextCommand } from './browser.mjs';
const $ = (id) => document.getElementById(id);
let engine,
    current,
    busy = false;
const association = () => ({
    document: current.document,
    revision: current.revision,
});
const download = (bytes, name) => {
    const url = URL.createObjectURL(new Blob([bytes])),
        link = document.createElement('a');
    link.href = url;
    link.download = name;
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 0);
};
async function refresh(previous) {
    const draft = previous && $('source').value !== previous.projection;
    current = await engine.snapshot();
    if (!draft) $('source').value = current.projection;
    $('status').textContent =
        `Document ${current.document}, revision ${current.revision}; ${current.trusted ? 'trusted' : 'untrusted'}; ${current.layout.state}; Undo ${current.history.cursor}/${current.history.steps}`;
    const { graph } = await engine.graph(association());
    $('graph').textContent = JSON.stringify(graph, null, 2);
    const old = $('frame').value;
    $('frame').replaceChildren(
        ...(graph?.frames ?? []).map((frame) => {
            const option = document.createElement('option');
            option.value = frame.id;
            option.textContent = frame.id;
            return option;
        }),
    );
    if ([...$('frame').options].some((o) => o.value === old)) $('frame').value = old;
}
function requireSuccess(result) {
    if (result.result.status)
        throw Error(`Native command refused (${result.result.status}); source retained`);
    return result;
}
// A query answers with its own fields and its status.
function requireAnswer(answer) {
    if (answer.status) throw Error(`Native query refused (${answer.status}); source retained`);
    return answer;
}
async function compose() {
    if (current.authorized) {
        current = await engine.compose(association());
        if (current.layout.state !== 'current')
            throw Error(
                `Composition unavailable (${current.layout.status}): ${current.layout.diagnostic || 'inspect source and repair'}`,
            );
    }
}
async function run(fn, allowDraft = false) {
    if (busy) return;
    if (!allowDraft && current && $('source').value !== current.projection) {
        $('error').textContent = 'Apply the source draft first';
        return;
    }
    const previous = current;
    busy = true;
    $('error').textContent = '';
    for (const e of document.querySelectorAll('button,input,select,textarea')) e.disabled = true;
    try {
        await fn();
    } catch (error) {
        $('error').textContent = error.message;
    } finally {
        if (engine) {
            try {
                await refresh(previous);
            } catch (error) {
                $('error').textContent = error.message;
            }
        }
        busy = false;
        for (const e of document.querySelectorAll('button,input,select,textarea'))
            e.disabled = !engine;
    }
}
for (const id of ['trust', 'undo', 'redo'])
    $(id).onclick = () =>
        run(async () => {
            current = requireSuccess(await engine.mutate(nextCommand(current), { kind: id }));
            await compose();
        });
$('new').onclick = () =>
    run(async () => {
        const token = nextCommand(current),
            source = new Uint8Array(await (await fetch('publishing-blank.litryn')).arrayBuffer());
        current = requireSuccess(await engine.openSource(token, source, 'Untitled.litryn'));
    });
$('open').onchange = () => {
    const file = $('open').files[0];
    if (!file) return;
    void run(async () => {
        const token = nextCommand(current),
            bytes = new Uint8Array(await file.arrayBuffer());
        current = requireSuccess(
            await (file.name.endsWith('.litryn-project')
                ? engine.openProject(
                      token,
                      bytes,
                      file.name.replace(/\.litryn-project$/, '.litryn'),
                  )
                : engine.openSource(token, bytes, file.name)),
        );
        // What of a project is not this build's: its pages may be set differently here.
        const { differs = [], releaseDiffers = [] } = current.result;
        $('result').textContent =
            differs.length || releaseDiffers.length
                ? JSON.stringify({ differs, releaseDiffers })
                : '';
    });
};
$('apply').onclick = () => {
    const text = $('source').value,
        old = current.projection;
    void run(async () => {
        let first = 0,
            end = old.length,
            nextEnd = text.length;
        while (first < end && first < nextEnd && old[first] === text[first]) first++;
        while (end > first && nextEnd > first && old[end - 1] === text[nextEnd - 1]) {
            end--;
            nextEnd--;
        }
        // Keep both UTF-16 endpoints outside surrogate pairs. The native source
        // projection still proves exact editable boundaries and preserves byte gaps.
        if (first && /[\uD800-\uDBFF]/.test(old[first - 1])) first--;
        if (end < old.length && /[\uDC00-\uDFFF]/.test(old[end])) {
            end++;
            nextEnd++;
        }
        current = requireSuccess(
            await engine.mutate(nextCommand(current), {
                kind: 'source',
                changes:
                    old === text
                        ? []
                        : [{ from: first, to: end, text: text.slice(first, nextEnd) }],
            }),
        );
        await compose();
    }, true);
};
$('resize').onclick = () => {
    const frame = $('frame').value,
        width = $('width').value;
    void run(async () => {
        if (!/^[1-9][0-9]{0,2}$/.test(width)) throw Error('Use a positive integer width in inches');
        current = requireSuccess(
            await engine.mutate(nextCommand(current), {
                kind: 'frame-geometry',
                frame,
                values: { width: { numerator: width, denominator: '1' } },
            }),
        );
        await compose();
    });
};
$('source-save').onclick = () =>
    run(async () => download((await engine.snapshot()).source, current.name));
$('project-save').onclick = () =>
    run(async () => {
        const result = await engine.saveProject(nextCommand(current));
        requireSuccess(result.state);
        download(result.bytes, current.name.replace(/\.litryn$/, '') + '.litryn-project');
    });
$('facts').onclick = () =>
    run(async () => {
        if (!current.layout.publication) throw Error('A current complete publication is required');
        const result = requireAnswer(
            await engine.facts(association(), current.layout.publication.publication),
        );
        const digest = [...new Uint8Array(await crypto.subtle.digest('SHA-256', result.bytes))]
            .map((n) => n.toString(16).padStart(2, '0'))
            .join('');
        download(result.bytes, 'layout.ltf');
        $('result').textContent =
            `LTF1LE ${result.bytes.length} bytes, SHA-256 ${digest}. Compare with the exact source and profile.`;
    });
$('preflight').onclick = () =>
    run(async () => {
        if (!current.layout.publication) throw Error('A current complete publication is required');
        const result = requireAnswer(
            await engine.preflight(association(), current.layout.publication.publication),
        );
        $('result').textContent = JSON.stringify(result.report, null, 2);
    });
for (const format of ['pdf', 'svg'])
    $(format).onclick = () => {
        const page = Number($('proof-page').value);
        void run(async () => {
            if (!current.layout.publication)
                throw Error('A current complete publication is required');
            if (format === 'svg' && (!Number.isSafeInteger(page) || page < 1))
                throw Error('Choose an SVG page from 1');
            const result = requireAnswer(
                await engine.proof(
                    association(),
                    current.layout.publication.publication,
                    format === 'svg' ? { format, page: page - 1 } : { format },
                ),
            );
            download(result.bytes, format === 'pdf' ? 'proof.pdf' : `proof-${page}.svg`);
            $('result').textContent =
                `${format.toUpperCase()} proof from document ${current.document}, revision ${current.revision}, publication ${result.publication}; ${result.bytes.length} bytes. Download requested; durable storage is not confirmed.`;
        });
    };
window.addEventListener('pagehide', () => engine?.close(), { once: true });
await run(async () => {
    engine = await createBrowserPublishing(new URL('./', location.href));
});
