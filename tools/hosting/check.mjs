// Real HTTP, sandboxed native workers and source/history, not a mock session model.
import assert from 'node:assert/strict';
import http from 'node:http';
const origin = 'https://litryn.munkworks.org',
    host = 'litryn.munkworks.org';
function request(route, method = 'GET', cookie, body, extra = {}) {
    const data = body === undefined ? Buffer.alloc(0) : Buffer.from(JSON.stringify(body));
    return new Promise((resolve, reject) => {
        const req = http.request(
            {
                hostname: '127.0.0.1',
                port: 8790,
                path: route,
                method,
                headers: {
                    Host: host,
                    ...(cookie ? { Cookie: cookie } : {}),
                    ...(method === 'POST'
                        ? {
                              Origin: origin,
                              'Content-Type':
                                  body === undefined
                                      ? 'application/x-www-form-urlencoded'
                                      : 'application/json',
                              'Content-Length': data.length,
                          }
                        : {}),
                    ...extra,
                },
            },
            (res) => {
                const chunks = [];
                res.on('data', (c) => chunks.push(c));
                res.on('end', () =>
                    resolve({
                        status: res.statusCode,
                        headers: res.headers,
                        text: Buffer.concat(chunks).toString(),
                    }),
                );
            },
        );
        req.on('error', reject);
        req.end(data);
    });
}
const opened = [];
async function create() {
    const r = await request('/new', 'POST');
    assert.equal(r.status, 303, r.text);
    assert.match(r.headers['set-cookie'][0], /Secure; HttpOnly; SameSite=Strict/);
    const s = { cookie: r.headers['set-cookie'][0].split(';')[0], base: r.headers.location };
    opened.push(s);
    return s;
}
async function post(s, route, data) {
    const r = await request(s.base + route, 'POST', s.cookie, data);
    assert.equal(r.status, 200, r.text);
    return JSON.parse(r.text);
}
try {
    assert.equal((await request('/')).status, 200);
    assert.equal((await request('/')).headers['referrer-policy'], 'strict-origin');
    assert.equal(
        (await request('/new', 'POST', undefined, undefined, { Origin: 'null' })).status,
        403,
    );
    assert.equal(
        (await request('/', 'GET', undefined, undefined, { Host: 'attacker.invalid' })).status,
        403,
    );
    assert.equal(
        (
            await request('/new', 'POST', undefined, undefined, {
                Origin: 'https://attacker.invalid',
            })
        ).status,
        403,
    );
    assert.equal(
        (await request('/new', 'POST', undefined, undefined, { 'Sec-Fetch-Site': 'cross-site' }))
            .status,
        403,
    );
    const a = await create(),
        b = await create();
    assert.notEqual(a.base, b.base);
    assert.notEqual(a.cookie, b.cookie);
    assert.equal((await request('/new', 'POST')).status, 503);
    assert.equal((await request(a.base + 'source')).status, 410);
    assert.equal((await request(b.base + 'source', 'GET', a.cookie)).status, 403);
    assert.equal(
        (await request(a.base + 'state', 'POST', a.cookie, {}, { Origin: 'http://127.0.0.1' }))
            .status,
        403,
    );
    const writer = 'writer-aaaaaaaaaaaaaaaaaaaa',
        page = 'page-aaaaaaaaaaaaaaaaaaaa';
    let state = await post(a, 'lease', { writer, page });
    const original = state.source,
        other = await request(b.base + 'source', 'GET', b.cookie);
    const edit = {
        writer,
        page,
        document: state.document,
        revision: state.revision,
        sequence: String(BigInt(state.highWater) + 1n),
        kind: 'source',
        changes: [{ from: state.units, to: state.units, text: '\nIsolated visitor.' }],
    };
    state = await post(a, 'command', edit);
    assert.notEqual(state.source, original);
    const once = state;
    state = await post(a, 'command', edit);
    assert.equal(state.replayed, true);
    assert.equal(state.revision, once.revision);
    assert.equal(state.cursor, once.cursor);
    assert.equal((await request(b.base + 'source', 'GET', b.cookie)).text, other.text);
    state = await post(a, 'command', {
        writer,
        page,
        document: state.document,
        revision: state.revision,
        sequence: String(BigInt(state.highWater) + 1n),
        kind: 'undo',
    });
    assert.equal(state.source, original);
    assert.equal((await request('/resume', 'GET', a.cookie)).headers.location, a.base);
    assert.equal((await request('/close', 'POST', b.cookie)).status, 303);
    opened.splice(opened.indexOf(b), 1);
    assert.equal((await request(b.base + 'state', 'GET', b.cookie)).status, 410);
    const c = await create();
    assert.notEqual(c.base, b.base);
    assert.equal((await request(c.base + 'source', 'GET', c.cookie)).text, other.text);
    console.log(
        'PASS real public adapter: Host/Origin/CSRF, cookie+capability isolation, two-worker bound, exact source/Undo, identical replay, close/replacement.',
    );
} finally {
    for (const s of opened) await request('/close', 'POST', s.cookie);
}
