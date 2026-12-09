// Public boundary: validates the external origin before translating it to the
// unchanged loopback host, and binds a session capability to an HttpOnly cookie.
import fs from 'node:fs/promises';
import path from 'node:path';
import http from 'node:http';
import { spawn, execFile } from 'node:child_process';
import { promisify } from 'node:util';
import { randomBytes } from 'node:crypto';
import { fileURLToPath } from 'node:url';
const exec = promisify(execFile),
    here = path.dirname(fileURLToPath(import.meta.url));
const [root, publicAddress = 'https://litryn.munkworks.org', port = '8790'] = process.argv.slice(2);
if (!root || !path.isAbsolute(root)) throw Error('Absolute hosting root required');
const publicUrl = new URL(publicAddress);
if (
    publicUrl.protocol !== 'https:' ||
    publicUrl.pathname !== '/' ||
    publicUrl.search ||
    publicUrl.hash ||
    publicUrl.username ||
    publicUrl.password
)
    throw Error('HTTPS origin required');
const origin = publicUrl.origin,
    limit = 2,
    idleMs = 2 * 60 * 60 * 1000;
const sessions = new Map();
let opening = 0,
    closing = false;
const nodeDir = path.dirname(path.dirname(process.execPath));
await fs.mkdir(path.join(root, 'run/sessions'), { recursive: true, mode: 0o700 });
const cookie = (req) =>
    /^([a-f0-9]{64})$/.exec(
        (req.headers.cookie || '')
            .split(';')
            .map((x) => x.trim())
            .find((x) => x.startsWith('__Host-litryn='))
            ?.slice(14) || '',
    )?.[1];
const respond = (res, status, body, type = 'text/plain; charset=utf-8') => {
    res.writeHead(status, { 'Content-Type': type });
    res.end(body);
};
function page(active = false) {
    return `<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Litryn</title><link rel="icon" href="/favicon.svg" type="image/svg+xml"><main><h1>Litryn</h1><p>Write, lay out and publish Litryn documents, with native composition and PDF output.</p><p>Your document and Undo history live in this server session only. Download your work before leaving. Sessions end after two hours without server activity, when you end them, or when the host stops. Documents are not saved to a server account.</p><p>Only two simultaneous editor sessions are available on this host.</p>${active ? '<p><a href="/resume">Return to your editor</a></p><form action="/close" method="post"><button>End my session and discard its server copy</button></form>' : '<form action="/new" method="post"><button>Start a private editing session</button></form>'}</main></html>`;
}
// The builder holds the same lock while publishing/pruning. A lease is written
// before releasing it, so cleanup cannot race a newly selected release.
async function releaseLock() {
    const lock = spawn(
        'flock',
        [
            '-x',
            path.join(root, 'run/releases.lock'),
            'sh',
            '-c',
            'printf "locked\\n"; cat >/dev/null',
        ],
        { stdio: ['pipe', 'pipe', 'pipe'] },
    );
    await new Promise((resolve, reject) => {
        lock.once('error', reject);
        lock.once('exit', () => reject(Error('Release lock failed')));
        lock.stdout.once('data', resolve);
    });
    return () => lock.stdin.end();
}
function prune() {
    void exec('bash', [path.join(here, 'prune.sh'), root], { timeout: 60000 }).catch((error) =>
        console.error('Release cleanup deferred:', error.message),
    );
}
async function retire(session) {
    if (session.closing) return session.closing;
    session.closing = (async () => {
        try {
            await exec('systemctl', ['--user', 'stop', session.unit], { timeout: 10000 });
        } catch (error) {
            if (!session.dead) {
                session.closing = null;
                throw error;
            }
        }
        sessions.delete(session.key);
        await fs.rm(session.directory, { recursive: true, force: true });
        prune();
    })();
    return session.closing;
}
async function createSession() {
    if (closing || sessions.size + opening >= limit)
        throw Object.assign(Error('All editor sessions are occupied. Please try later.'), {
            status: 503,
        });
    opening++;
    let session, unlock, pendingDirectory;
    try {
        unlock = await releaseLock();
        const release = await fs.realpath(path.join(root, 'current'));
        if (!release.startsWith(path.join(root, 'releases') + path.sep))
            throw Error('Invalid release');
        const manifest = JSON.parse(
            await fs.readFile(path.join(release, 'build/editor-app/manifest.json'), 'utf8'),
        );
        const id = randomBytes(8).toString('hex'),
            key = randomBytes(32).toString('hex');
        const directory = path.join(root, 'run/sessions', id),
            unit = `litryn-session-${id}.scope`;
        if (Buffer.byteLength(path.join(directory, 'backend.sock')) > 100)
            throw Error('Hosting path is too long for Unix sockets');
        await fs.mkdir(directory, { mode: 0o700 });
        pendingDirectory = directory;
        await fs.writeFile(path.join(directory, 'release-path'), release + '\n', { mode: 0o600 });
        const log = await fs.open(path.join(root, 'logs', `session-${id}.log`), 'a', 0o600);
        if (closing) {
            await log.close();
            throw Error('Host is stopping');
        }
        const args = [
            '--user',
            '--scope',
            '--quiet',
            `--unit=${unit}`,
            '-p',
            'MemoryMax=768M',
            '-p',
            'MemorySwapMax=0',
            '-p',
            'TasksMax=96',
            '-p',
            'CPUQuota=100%',
            path.join(root, 'tools/bubblewrap/usr/bin/bwrap'),
            '--unshare-all',
            '--new-session',
            '--die-with-parent',
            '--clearenv',
            '--ro-bind',
            '/usr',
            '/usr',
            '--ro-bind',
            '/lib',
            '/lib',
            '--ro-bind',
            '/lib64',
            '/lib64',
            '--symlink',
            'usr/bin',
            '/bin',
            '--ro-bind',
            nodeDir,
            '/node',
            '--ro-bind',
            release,
            '/release',
            '--ro-bind',
            here,
            '/hosting',
            '--bind',
            directory,
            '/session',
            '--proc',
            '/proc',
            '--dev',
            '/dev',
            '--tmpfs',
            '/tmp',
            '--dir',
            '/run',
            '--chdir',
            '/tmp',
            '--setenv',
            'PATH',
            '/node/bin:/usr/bin:/bin',
            '--setenv',
            'LANG',
            'C.UTF-8',
            '/node/bin/node',
            '--max-old-space-size=192',
            '/hosting/session.mjs',
        ];
        const child = spawn('systemd-run', args, { stdio: ['ignore', log.fd, log.fd] });
        await log.close();
        session = {
            id,
            key,
            unit,
            directory,
            child,
            last: Date.now(),
            active: 0,
            build: manifest.commit,
        };
        let failed;
        child.on('error', (e) => {
            failed = e;
        });
        child.on('exit', () => {
            session.dead = true;
        });
        const deadline = Date.now() + 15000;
        while (true) {
            if (closing || failed || session.dead) throw Error('Editor sandbox failed to start');
            try {
                const info = JSON.parse(
                    await fs.readFile(path.join(directory, 'info.json'), 'utf8'),
                );
                const local = new URL(info.url);
                if (
                    local.hostname !== '127.0.0.1' ||
                    local.protocol !== 'http:' ||
                    !/^\/[a-f0-9]{48}\/$/.test(local.pathname) ||
                    info.build !== manifest.commit
                )
                    throw Error('Invalid editor identity');
                session.local = local;
                break;
            } catch (e) {
                if (e.code !== 'ENOENT') throw e;
            }
            if (Date.now() >= deadline) throw Error('Editor sandbox startup deadline exceeded');
            await new Promise((r) => setTimeout(r, 50));
        }
        sessions.set(key, session);
        return session;
    } catch (e) {
        if (session) await retire(session);
        throw e;
    } finally {
        try {
            if (!session && pendingDirectory)
                await fs.rm(pendingDirectory, { recursive: true, force: true });
        } finally {
            unlock?.();
            opening--;
        }
    }
}
const server = http.createServer(async (req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    res.setHeader('Referrer-Policy', 'no-referrer');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.setHeader(
        'Content-Security-Policy',
        "default-src 'none'; img-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'",
    );
    if (closing) return respond(res, 503, 'Host is stopping');
    const refusal =
        req.headers.host !== publicUrl.host
            ? 'host'
            : req.headers.origin && req.headers.origin !== origin
              ? 'origin'
              : req.headers['sec-fetch-site'] === 'cross-site'
                ? 'cross-site'
                : req.headers.upgrade
                  ? 'upgrade'
                  : req.headers.range
                    ? 'range'
                    : !req.url || req.url.length > 256
                      ? 'path'
                      : null;
    if (refusal) return respond(res, 403, `Request refused: ${refusal}`);
    if (!['GET', 'POST'].includes(req.method)) return respond(res, 405, 'Method refused');
    const length = req.headers['content-length'];
    if (
        req.headers['transfer-encoding'] ||
        (length !== undefined && !/^\d{1,8}$/.test(length)) ||
        Number(length || 0) > 8388608
    )
        return respond(res, 413, 'Body refused');
    if (req.method === 'GET' && Number(length || 0) !== 0)
        return respond(res, 400, 'GET body refused');
    if (req.method === 'POST' && req.headers.origin !== origin)
        return respond(res, 403, 'Origin required');
    let session = sessions.get(cookie(req));
    if (session?.dead) {
        await retire(session);
        session = null;
    }
    try {
        if (
            req.method === 'GET' &&
            /^\/\.well-known\/acme-challenge\/[A-Za-z0-9_-]+$/.test(req.url)
        ) {
            try {
                return respond(res, 200, await fs.readFile(path.join(root, 'acme', req.url)));
            } catch (error) {
                if (error.code === 'ENOENT') return respond(res, 404, 'Challenge unavailable');
                throw error;
            }
        }
        if (req.method === 'GET' && req.url === '/favicon.svg')
            return respond(
                res,
                200,
                '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" rx="5" fill="#243747"/><path d="M10 7v18h14v-4H14V7z" fill="white"/></svg>',
                'image/svg+xml',
            );
        if (req.method === 'GET' && req.url === '/health')
            return respond(
                res,
                200,
                JSON.stringify({ service: 'litryn-host', pid: process.pid }),
                'application/json',
            );
        if (req.method === 'GET' && req.url === '/') {
            // Form navigation must carry a real Origin. no-referrer would produce
            // Origin: null; send only the origin, never an editor capability path.
            res.setHeader('Referrer-Policy', 'strict-origin');
            return respond(res, 200, page(!!session), 'text/html; charset=utf-8');
        }
        if (req.method === 'POST' && ['/new', '/close'].includes(req.url)) {
            if (Number(length || 0) !== 0) return respond(res, 400, 'Unexpected form payload');
            if (req.url === '/close') {
                if (session?.active)
                    return respond(
                        res,
                        409,
                        'An operation is finishing; try ending the session again.',
                    );
                if (session) await retire(session);
                res.setHeader(
                    'Set-Cookie',
                    '__Host-litryn=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0',
                );
                res.writeHead(303, { Location: '/' });
                res.end();
                return;
            }
            if (!session) session = await createSession();
            res.setHeader(
                'Set-Cookie',
                `__Host-litryn=${session.key}; Path=/; Secure; HttpOnly; SameSite=Strict`,
            );
            res.writeHead(303, { Location: session.local.pathname });
            res.end();
            return;
        }
        if (req.method === 'GET' && req.url === '/resume' && session) {
            res.writeHead(303, { Location: session.local.pathname });
            res.end();
            return;
        }
        if (!session)
            return respond(
                res,
                410,
                'This editor session is unavailable. Open / to start a new one. Download or copy any recoverable browser draft first.',
            );
        if (!req.url.startsWith(session.local.pathname))
            return respond(res, 403, 'Session capability refused');
        session.last = Date.now();
        session.active++;
        const headers = { ...req.headers, host: session.local.host };
        delete headers.cookie;
        delete headers['x-forwarded-host'];
        delete headers['x-forwarded-proto'];
        if (headers.origin) headers.origin = session.local.origin;
        const upstream = http.request(
            {
                socketPath: path.join(session.directory, 'backend.sock'),
                path: req.url,
                method: req.method,
                headers,
            },
            (reply) => {
                res.writeHead(reply.statusCode, reply.headers);
                reply.pipe(res);
            },
        );
        let finished = false;
        const finish = () => {
            if (!finished) {
                finished = true;
                session.active--;
                session.last = Date.now();
            }
        };
        res.once('close', () => {
            finish();
            if (!res.writableEnded) upstream.destroy();
        });
        upstream.on('error', () => {
            finish();
            if (!res.headersSent) res.writeHead(502);
            res.end('Native editor unavailable; preserve your browser draft.');
        });
        req.on('aborted', () => upstream.destroy());
        req.pipe(upstream);
    } catch (e) {
        console.error('Request failed:', e.message);
        if (!res.headersSent)
            respond(
                res,
                e.status || 503,
                e.status ? e.message : 'Editor unavailable; see host log.',
            );
        else res.end();
    }
});
server.headersTimeout = 5000;
server.requestTimeout = 10000;
server.maxConnections = 64;
server.on('upgrade', (_req, socket) => socket.destroy());
server.on('connect', (_req, socket) => socket.destroy());
const timer = setInterval(() => {
    for (const s of sessions.values())
        if (s.dead || (!s.active && Date.now() - s.last > idleMs))
            void retire(s).catch(() => console.error('Session cleanup pending:', s.id));
}, 30000);
timer.unref();
await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(Number(port), '127.0.0.1', resolve);
});
console.log(
    `Litryn hosting ${origin}; loopback ${port}; max ${limit} sessions; idle expiry 2h. In-memory documents.`,
);
async function stop() {
    if (closing) return;
    closing = true;
    clearInterval(timer);
    server.close();
    while (opening) await new Promise((r) => setTimeout(r, 50));
    await Promise.all([...sessions.values()].map(retire));
    server.closeAllConnections();
    process.exit();
}
process.once('SIGTERM', () => void stop());
process.once('SIGINT', () => void stop());
