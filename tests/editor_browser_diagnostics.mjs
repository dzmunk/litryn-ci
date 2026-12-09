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

export function browserDiagnostics(child, profile) {
    const history = [];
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
        report(error, socket) {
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
