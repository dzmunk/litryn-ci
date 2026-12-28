// Bounded transport observations. Never retain script bodies, source, cookies,
// command arguments or capability URLs in shared failure output.
import fs from 'node:fs/promises';

export function redactBrowserText(value) {
    return String(value)
        .replace(/[a-z][a-z0-9+.-]*:\/\/[^\s"'<>]+/gi, (raw) => {
            try {
                const url = new URL(raw);
                return (url.origin === 'null' ? url.protocol : url.origin) + '/<redacted>';
            } catch {
                return '<redacted-url>';
            }
        })
        .replace(/[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}/gi, '<redacted-id>')
        .replace(/[a-f0-9]{32,}/gi, '<redacted-token>')
        .replace(/\b(?:set-cookie|cookie|authorization)\s*[:=][^\r\n]*/gi, '<redacted-header>');
}

// Runs in each document of a page as it begins: the last 64 events of the keyboard, the pointer and
// the focus that any of the page's frames heard, kept on its top window (`litrynInputRing`) for a
// failure's record, which so tells a key whose text never came and what had the keyboard then. The
// characters typed are not named.
export function inputRing() {
    const named = (e) =>
        e?.nodeName ? e.nodeName.toLowerCase() + (e.id ? '#' + e.id : '') : 'window';
    const heard = (event) => {
        try {
            const ring = (top.litrynInputRing ??= []);
            ring.push({
                at: Math.round(top.performance.now()),
                event: event.type,
                on: named(event.target),
                key: event.key?.length === 1 ? 'character' : event.key,
                input: event.inputType,
                unfocused: document.hasFocus() ? undefined : true,
            });
            if (ring.length > 64) ring.shift();
        } catch {
            // A frame of another origin than its top window's keeps none.
        }
    };
    const types = ['keydown', 'keypress', 'beforeinput', 'input', 'pointerdown', 'pointerup'];
    for (const type of [...types, 'focusin', 'focusout'])
        addEventListener(type, heard, { capture: true, passive: true });
}

// A remote object as text, as a console prints an argument: a string as itself, any other value
// by its value or description.
const remoteText = (o) =>
    o.type === 'string'
        ? o.value
        : (o.unserializableValue ??
          o.description ??
          (o.type === 'undefined' ? 'undefined' : JSON.stringify(o.value)));

// A Chrome DevTools event as the WebDriver BiDi `log.entryAdded` entry Firefox records for the same
// error, so a journey fails in both browsers on the same evidence: `console.error` and a failed
// `console.assert` (type `console`), an uncaught exception or rejection (type `javascript`), and
// an error the browser itself logs, such as a failed load or an intervention (type: its source).
// `target` names where it arose: the page (with its same-process frames), a frame or a worker.
// Any other event, a warning or a passing assertion gives undefined.
export function chromeLogEntry(message, target = 'page') {
    const p = message.params || {};
    let entry;
    if (
        message.method === 'Runtime.consoleAPICalled' &&
        (p.type === 'error' || p.type === 'assert')
    )
        entry = {
            type: 'console',
            method: p.type,
            text: (p.args || []).map(remoteText).join(' '),
            stackTrace: p.stackTrace,
        };
    else if (message.method === 'Runtime.exceptionThrown') {
        const d = p.exceptionDetails || {};
        const thrown = d.exception ? remoteText(d.exception) : d.text;
        entry = {
            type: 'javascript',
            // The message as Firefox gives it; the frames are in stackTrace.
            text: String(thrown ?? d.text).split(/\n\s+at /)[0],
            stackTrace: d.stackTrace,
        };
    } else if (
        message.method === 'Log.entryAdded' &&
        p.entry?.level === 'error' &&
        // The page's copy of what a worker logs: the worker's own session reports it.
        p.entry.source !== 'worker'
    )
        entry = {
            type: p.entry.source,
            text: p.entry.text,
            url: p.entry.url,
            stackTrace: p.entry.stackTrace,
        };
    else return undefined;
    return {
        type: 'event',
        method: 'log.entryAdded',
        params: { ...entry, level: 'error', source: { target } },
    };
}

// Whether an entry Firefox logged is a font it was still fetching when the page was left or loaded
// again (NS_BINDING_ABORTED): the load it belonged to is gone, and nothing on the page failed.
export function firefoxLoadLeft(message) {
    return (
        message.method === 'log.entryAdded' &&
        /^downloadable font: download failed .*: status=2152398850 /.test(message.params.text)
    );
}

export function browserDiagnostics(child, profile) {
    const history = [],
        keyboard = [];
    let stderr = '',
        endpoint,
        selected,
        requested,
        reported;
    const note = (kind, fields = {}) => {
        history.push({ ms: Math.round(performance.now()), kind, ...fields });
        if (history.length > 96) history.shift();
    };
    child.stderr.on('data', (chunk) => {
        stderr = (stderr + chunk).slice(-16384);
    });
    child.on('exit', (code, signal) => note('browser-exit', { code, signal }));
    child.on('error', (error) =>
        note('browser-error', { error: redactBrowserText(error.message) }),
    );
    const read = async (file) => {
        try {
            return (await fs.readFile(file, 'utf8')).slice(0, 8192);
        } catch {
            return 'unavailable';
        }
    };
    const health = async () => {
        const cgroup = (await read('/proc/self/cgroup'))
            .split('\n')
            .find((line) => line.startsWith('0::'))
            ?.slice(3);
        const resources = { pid1: await read('/proc/1/comm'), memory: await read('/proc/meminfo') };
        if (cgroup)
            for (const name of [
                'pids.current',
                'pids.max',
                'memory.current',
                'memory.max',
                'memory.events',
            ])
                resources[name] = await read('/sys/fs/cgroup' + cgroup + '/' + name);
        try {
            const shm = await fs.statfs('/dev/shm');
            resources.shmAvailableBytes = shm.bavail * shm.bsize;
        } catch {
            resources.shmAvailableBytes = 'unavailable';
        }
        return resources;
    };
    const probe = async (url) => {
        try {
            const response = await fetch(url, {
                signal: AbortSignal.timeout(1000),
                redirect: 'manual',
            });
            if (url === requested) {
                await response.body?.cancel();
                return { status: response.status };
            }
            const body = await response.json();
            if (url.endsWith('/json/protocol'))
                return {
                    version: body.version,
                    navigate: body.domains
                        .find((d) => d.domain === 'Page')
                        ?.commands.find((c) => c.name === 'navigate')
                        ?.returns?.map((p) => p.name),
                    inspectorEvents: body.domains
                        .find((d) => d.domain === 'Inspector')
                        ?.events?.map((e) => e.name),
                };
            return Array.isArray(body)
                ? body
                      .slice(0, 8)
                      .map((p) => ({ id: p.id, type: p.type, url: redactBrowserText(p.url) }))
                : { Browser: body.Browser, 'Protocol-Version': body['Protocol-Version'] };
        } catch (error) {
            return { error: redactBrowserText(error.message) };
        }
    };
    return {
        note,
        endpoint(url, target) {
            endpoint = `http://127.0.0.1:${new URL(url).port}`;
            selected = target?.id;
        },
        navigation(url) {
            requested = url;
            note('navigation', { url: redactBrowserText(url) });
        },
        event(message) {
            if (!/^(Page\.(frame|load|domContent)|Inspector\.)/.test(message.method || '')) return;
            const p = message.params || {};
            note('event', {
                method: message.method,
                frameId: p.frameId || p.frame?.id,
                loaderId: p.loaderId || p.frame?.loaderId,
                url: p.frame?.url ? redactBrowserText(p.frame.url) : undefined,
                reason: p.reason ? redactBrowserText(p.reason) : undefined,
            });
        },
        // Whether the page had the keyboard after a navigation, in a window that holds it: what is
        // typed is refused without it, and the page's own record of events begins too late to say.
        keyboard(held) {
            keyboard.push({ ms: Math.round(performance.now()), held });
        },
        // `extra` adds what the page itself kept, such as its requests.
        report(error, socket, extra = {}) {
            if (reported) return reported;
            reported = (async () => {
                const [targets, version, protocol, http, status, resources] = await Promise.all([
                    endpoint ? probe(endpoint + '/json/list') : null,
                    endpoint ? probe(endpoint + '/json/version') : null,
                    endpoint ? probe(endpoint + '/json/protocol') : null,
                    requested && new URL(requested).hostname === '127.0.0.1'
                        ? probe(requested)
                        : null,
                    read(`/proc/${child.pid}/status`),
                    health(),
                ]);
                console.error(
                    JSON.stringify({
                        browserBoundary: {
                            error: redactBrowserText(error.message),
                            pid: child.pid,
                            profile,
                            selected,
                            socketState: socket?.readyState,
                            exitCode: child.exitCode,
                            signal: child.signalCode,
                            targets,
                            version,
                            protocol,
                            http,
                            status,
                            resources,
                            stderr: redactBrowserText(stderr),
                            history,
                            keyboard: keyboard.length ? keyboard : undefined,
                            ...JSON.parse(redactBrowserText(JSON.stringify(extra))),
                        },
                    }),
                );
            })().catch((failure) =>
                console.error(
                    'Browser diagnostics unavailable: ' + redactBrowserText(failure.message),
                ),
            );
            return reported;
        },
    };
}
