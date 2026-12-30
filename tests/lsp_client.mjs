// A client of `litryn lsp`: runs it, frames what it is told and reads what it says. Anything on its
// standard output that is no framed message ends the test.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';

const PATIENCE = 30_000; // Milliseconds for one answer, on a machine with other work.

export class LanguageClient {
    #buffer = Buffer.alloc(0);
    #waiting = new Set();
    #next = 1;

    /** The last list of problems told for each URI. */
    lists = new Map();
    /** Every message heard, in order. */
    heard = [];

    constructor(litryn, options = {}) {
        this.child = spawn(litryn, ['lsp'], { stdio: ['pipe', 'pipe', 'pipe'], ...options });
        this.errors = '';
        this.child.stderr.on('data', (bytes) => (this.errors += bytes));
        this.child.stdin.on('error', () => {}); // It may leave before it has read all.
        this.child.stdout.on('data', (bytes) => {
            this.#buffer = Buffer.concat([this.#buffer, bytes]);
            this.#read();
        });
        this.ended = new Promise((resolve) =>
            this.child.on('close', (status, signal) => {
                this.status = signal ?? status;
                this.#look();
                resolve(this.status);
            }),
        );
    }

    #read() {
        for (;;) {
            const head = this.#buffer.indexOf('\r\n\r\n');
            if (head < 0) return;
            const said = /^Content-Length: (\d+)$/.exec(this.#buffer.subarray(0, head).toString());
            assert(said, `no header: ${this.#buffer.subarray(0, head)}`);
            const end = head + 4 + Number(said[1]);
            if (this.#buffer.length < end) return;
            const message = JSON.parse(this.#buffer.subarray(head + 4, end).toString());
            this.#buffer = this.#buffer.subarray(end);
            this.heard.push(message);
            if (message.method === 'textDocument/publishDiagnostics')
                this.lists.set(message.params.uri, message.params.diagnostics);
            this.#look();
        }
    }

    #look() {
        for (const waiting of this.#waiting) waiting();
    }

    /** What `found` gives once it gives anything, tried again with each message heard. */
    until(what, found) {
        return new Promise((resolve, reject) => {
            const settle = (give, value) => {
                clearTimeout(timer);
                this.#waiting.delete(look);
                give(value);
            };
            const look = () => {
                const value = found();
                if (value !== undefined) settle(resolve, value);
                else if (this.status !== undefined)
                    settle(reject, new Error(`${what}: it ended (${this.status}) ${this.errors}`));
            };
            const timer = setTimeout(
                () => settle(reject, new Error(`${what}: not heard`)),
                PATIENCE,
            );
            this.#waiting.add(look);
            look();
        });
    }

    /** Sends bytes as they are. */
    raw(bytes) {
        this.child.stdin.write(bytes);
    }

    /** Sends a message; `encoding` 'latin1' for one whose texts hold a byte in each character. */
    send(message, encoding = 'utf8') {
        const body = Buffer.from(JSON.stringify({ jsonrpc: '2.0', ...message }), encoding);
        this.raw(Buffer.concat([Buffer.from(`Content-Length: ${body.length}\r\n\r\n`), body]));
    }

    notify(method, params) {
        this.send({ method, params });
    }

    /** The answer to a request: its result, or the test's failure when it is refused. */
    async request(method, params) {
        const id = this.#next++;
        this.send({ id, method, params });
        const answer = await this.until(method, () =>
            this.heard.find((m) => m.id === id && m.method === undefined),
        );
        assert.equal(answer.error, undefined, `${method}: ${JSON.stringify(answer.error)}`);
        return answer.result;
    }

    async start(params = {}) {
        const result = await this.request('initialize', {
            processId: null,
            rootUri: null,
            capabilities: {
                textDocument: {
                    documentSymbol: { hierarchicalDocumentSymbolSupport: true },
                    publishDiagnostics: { versionSupport: true },
                },
            },
            ...params,
        });
        this.notify('initialized', {});
        return result;
    }

    /** Opens a file with this text: a string, or its bytes, which are sent as they are. */
    open(uri, text, version = 1) {
        const bytes = Buffer.isBuffer(text);
        const textDocument = {
            uri,
            languageId: 'litryn',
            version,
            text: bytes ? text.toString('latin1') : text,
        };
        this.send(
            { method: 'textDocument/didOpen', params: { textDocument } },
            bytes ? 'latin1' : 'utf8',
        );
    }

    /** Changes a file: `changes` as the protocol has them, or its whole new text. */
    change(uri, version, changes) {
        const contentChanges = typeof changes === 'string' ? [{ text: changes }] : changes;
        this.notify('textDocument/didChange', { textDocument: { uri, version }, contentChanges });
    }

    close(uri) {
        this.notify('textDocument/didClose', { textDocument: { uri } });
    }

    /** Waits until the list last told for a file is this one. */
    async told(uri, wanted, what = uri) {
        const same = () => {
            const list = this.lists.get(uri);
            return list && JSON.stringify(list) === JSON.stringify(wanted) ? list : undefined;
        };
        await this.until(what, same).catch((error) => {
            assert.deepEqual(this.lists.get(uri), wanted, what);
            throw error;
        });
    }

    /** Ends the session: the exit status. */
    async stop() {
        await this.request('shutdown');
        this.notify('exit');
        return this.ended;
    }
}
