// Bounded observations of the real hyphenation journey; never dispatch an action.
export async function installHyphenationTrace(browser) {
    await browser.evaluate(
        `(${function () {
            const trace = (window.hyphenationGesture = { events: [], serial: 0, enabled: false });
            const label = (e) =>
                e
                    ? {
                          tag: e.tagName,
                          id: e.id,
                          command: e.dataset?.command,
                          field: e.closest?.('[data-test^="typography."]')?.dataset.test,
                      }
                    : null;
            const rect = (e) => (e ? e.getBoundingClientRect().toJSON() : null);
            trace.observe = (
                selector = '[data-test="typography.hyphenation"] .kit-dropdown__trigger',
                point,
            ) => {
                const matches = [...document.querySelectorAll(selector)],
                    e = matches[0];
                const r = e?.getBoundingClientRect();
                const p = point || (r && { x: r.x + r.width / 2, y: r.y + r.height / 2 });
                const panel = document.querySelector('[data-test="composition.form"]');
                const input = e;
                const ancestors = [];
                for (let a = e?.parentElement; a && ancestors.length < 8; a = a.parentElement) {
                    const s = getComputedStyle(a);
                    if (s.overflowX !== 'visible' || s.overflowY !== 'visible')
                        ancestors.push({
                            element: label(a),
                            rect: rect(a),
                            overflow: [s.overflowX, s.overflowY],
                            scroll: [a.scrollLeft, a.scrollTop],
                            client: [a.clientWidth, a.clientHeight],
                        });
                }
                const hit = p ? document.elementFromPoint(p.x, p.y) : null;
                const d = JSON.parse(document.querySelector('#diagnostics').textContent);
                const preview =
                    document.querySelector('#native-frame')?.contentWindow?.litrynPreview;
                const model = document
                    .querySelector('.cm-content')
                    ?.cmTile?.root?.view.state.doc.toString();
                let hash = 2166136261;
                for (const c of model || '') hash = Math.imul(hash ^ c.codePointAt(0), 16777619);
                const source = { length: model?.length, hash: hash >>> 0 };
                return {
                    selector,
                    count: matches.length,
                    connected: !!e?.isConnected,
                    disabled: !!e?.disabled,
                    value: input?.value,
                    rect: rect(e),
                    point: p,
                    viewport: { width: innerWidth, height: innerHeight, dpr: devicePixelRatio },
                    panel: { rect: rect(panel), scroll: panel?.closest('aside')?.scrollTop },
                    ancestors,
                    hit: label(hit),
                    hits: p ? document.elementsFromPoint(p.x, p.y).slice(0, 6).map(label) : [],
                    targetHit: !!e && !!hit && (hit === e || e.contains(hit)),
                    focus: label(document.activeElement),
                    document: d.document,
                    revision: d.revision,
                    queue: Object.fromEntries(
                        Object.entries(d.queue).filter(([k]) => !k.endsWith('Url')),
                    ),
                    source,
                    reader: preview?.identity,
                    // Not a wait for the current page: what the page shows, recorded.
                    active: preview?.isActive(),
                    input: preview?.observe().input,
                    errors: [...document.querySelectorAll('[data-test="typography.setting-error"]')]
                        .filter((e) => !e.hidden)
                        .map((e) => e.textContent),
                };
            };
            trace.add = (event, details = {}) => {
                if (!trace.enabled) return;
                trace.events.push({ serial: ++trace.serial, event, ...details });
                if (trace.events.length > 64) trace.events.shift();
            };
            for (const type of [
                'keydown',
                'change',
                'pointerdown',
                'pointerup',
                'mousedown',
                'mouseup',
                'click',
                'submit',
                'focusin',
                'focusout',
            ])
                document.addEventListener(
                    type,
                    (event) => {
                        if (!trace.enabled) return;
                        const entry = {
                            type,
                            target: label(event.target),
                            form: label(event.target.closest?.('form')),
                            submitter: label(event.submitter),
                            trusted: event.isTrusted,
                            defaultPrevented: event.defaultPrevented,
                            point: { x: event.clientX, y: event.clientY },
                            observation: trace.observe(
                                undefined,
                                typeof event.clientX === 'number'
                                    ? { x: event.clientX, y: event.clientY }
                                    : undefined,
                            ),
                        };
                        trace.add('input', entry);
                        queueMicrotask(() => {
                            entry.defaultPreventedAfter = event.defaultPrevented;
                        });
                    },
                    true,
                );
            const original = window.fetch;
            const identity = (body) =>
                Object.fromEntries(
                    ['document', 'revision', 'sequence', 'kind', 'field', 'value']
                        .filter((k) => body?.[k] !== undefined)
                        .map((k) => [k, body[k]]),
                );
            window.fetch = async (...args) => {
                const route = String(args[0]);
                const selected = ['command', 'composition-state'].includes(route);
                const body = selected && args[1]?.body ? JSON.parse(args[1].body) : null;
                if (selected) trace.add('request', { route, identity: identity(body) });
                const response = await original(...args);
                if (selected)
                    void response
                        .clone()
                        .json()
                        .then((result) =>
                            trace.add('receipt', {
                                route,
                                request: identity(body),
                                identity: identity(result),
                                status: result.status,
                                cursor: result.cursor,
                                steps: result.steps,
                                publication: result.artifact
                                    ? {
                                          revision: result.artifact.revision,
                                          publication: result.artifact.publication,
                                          generation: result.artifact.generation,
                                      }
                                    : null,
                                hyphenation: result.composition?.hyphenation,
                            }),
                        )
                        .catch(() => trace.add('receipt-unavailable', { route }));
                return response;
            };
        }.toString()})()`,
    );
}

export async function observeHyphenation(browser, app, stage, selector) {
    const native = app.snapshot();
    const observation = await browser.evaluate(`(()=>{const t=window.hyphenationGesture;
    const model=document.querySelector('.cm-content')?.cmTile?.root?.view.state.doc.toString();
    const observation=t.observe(${JSON.stringify(selector)});
    const source={modelLength:model?.length,modelMatches:model===${JSON.stringify(native.projection)}};
    t.add('stage',{stage:${JSON.stringify(stage)},observation,source});
    return {observation,source,events:t.events};})()`);
    return {
        stage,
        browser: browser.version,
        native: {
            build: native.build,
            document: native.document,
            revision: native.revision,
            cursor: native.cursor,
            steps: native.steps,
            highWater: native.highWater,
            sourceLength: Buffer.from(native.source, 'base64').length,
            preview: native.preview,
            publication: native.artifact
                ? {
                      revision: native.artifact.revision,
                      publication: native.artifact.publication,
                      generation: native.artifact.generation,
                  }
                : null,
        },
        ...observation,
    };
}
