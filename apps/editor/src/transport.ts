import type { StageTiming } from './core/stage_timing';
import { type CarriedUpdate, openExchange } from './exchange';
import type { Snapshot } from './protocol';
import { parseSnapshot } from './protocol';

// The transport service: the writer and page identity of this tab and exact request replay
// (EDITOR_APP "Ownership and commit boundary"). It times the session's commands and renders, and
// reads a typed command's one exchange (EDITOR_APP "Rendering ahead").
interface TransportRuntime {
    identity: { page: string; writer: string };
    fetch: typeof fetch;
    now: () => number;
    timeout: (milliseconds: number) => AbortSignal;
}

/** A command's exchange: its reply, then the render it carries (null when it carries none), and
 * that render's publication update (null when it carries none). */
export type Exchange = {
    reply: Snapshot;
    rendered: Promise<Snapshot | null>;
    update: Promise<CarriedUpdate | null>;
};

export interface Transport {
    readonly page: string;
    readonly writer: string;
    post(route: string, body: Record<string, unknown>): Promise<Snapshot>;
    /** A command whose exchange carries the render of the revision it makes (`body.render`). */
    exchange(body: Record<string, unknown>): Promise<Exchange>;
}

/** One answer the transport read, for a test that opts in (`litrynExchangeObservations`):
 * scalars only, no source or publication. A render an exchange carried starts when its
 * command's reply arrived. */
type ExchangeObservation = {
    route: string;
    start: number;
    end: number;
    kind?: unknown;
    sequence?: unknown;
    requestRevision?: unknown;
    document: string;
    revision: string;
    highWater: string;
    cursor: number;
    steps: number;
    artifact: { publication: string; generation: string } | null;
    commandCpuUs?: number;
    usage?: unknown;
    serverTiming: string;
};
declare global {
    // eslint-disable-next-line no-var
    var litrynExchangeObservations: ExchangeObservation[] | undefined;
}
function observe(
    route: string,
    body: Record<string, unknown>,
    reply: Snapshot,
    times: { start: number; end: number; serverTiming: string },
) {
    const records = globalThis.litrynExchangeObservations;
    if (!Array.isArray(records) || records.length >= 256) return;
    records.push({
        route,
        ...times,
        kind: body.kind,
        sequence: body.sequence,
        requestRevision: body.revision,
        document: reply.document,
        revision: reply.revision,
        highWater: reply.highWater,
        cursor: reply.cursor,
        steps: reply.steps,
        artifact: reply.artifact && {
            publication: reply.artifact.publication,
            generation: reply.artifact.generation,
        },
        commandCpuUs: reply.commandCpuUs,
        usage: reply.usage,
    });
}

interface Wire {
    readonly sendFetch: typeof fetch;
    readonly timeout: (milliseconds: number) => AbortSignal;
    /** The error a request that got no answer throws: a lost connection. */
    readonly lost: (cause: unknown) => Error;
    /** The error a request for a document or revision the host no longer holds throws (409):
     * the request overtaken by a change, not the editor's fault. */
    readonly stale: () => Error;
}

/** A host's refusal of a request, as `wire` names it. */
async function refused(wire: Wire, response: Response) {
    const text = (await response.text()).slice(0, 512);
    return response.status === 409 ? wire.stale() : Error(text);
}

/** `fetch`, its failure to get any answer a lost connection. */
async function reach(wire: Wire, ...args: Parameters<typeof fetch>) {
    try {
        return await wire.sendFetch(...args);
    } catch (error) {
        throw wire.lost(error);
    }
}

// The source of the newest reply, which the next request names so its reply can carry only what
// changed (host/source_delta.mjs): the bytes and their projection.
type HeldSource = { name: string; bytes: Uint8Array; projection: string };
type Base64Bytes = { toBase64?: () => string };
type Base64Codec = { fromBase64?: (text: string) => Uint8Array };

const fromBase64 = (text: string) =>
    (Uint8Array as Base64Codec).fromBase64?.(text) ??
    Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
function toBase64(bytes: Uint8Array) {
    const own = (bytes as Base64Bytes).toBase64;
    if (own) return own.call(bytes);
    let text = '';
    for (let i = 0; i < bytes.length; i += 0x8000)
        text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
    return btoa(text);
}
const count = (value: unknown, limit: number) =>
    Number.isSafeInteger(value) && (value as number) >= 0 && (value as number) <= limit;

/** The reply with its whole source and projection, and the source to hold for the next request. */
function withSource(item: Record<string, unknown>, base: HeldSource | null) {
    const delta = item.sourceDelta as Record<string, unknown> | undefined;
    let bytes: Uint8Array | null = null;
    if (delta !== undefined) {
        if (!base || delta.base !== base.name) throw Error('Source delta against an unknown base');
        const { from, to, length, projectionFrom, projectionTo, projectionLength } = delta;
        if (
            !count(to, base.bytes.length) ||
            !count(from, to as number) ||
            !count(projectionTo, base.projection.length) ||
            !count(projectionFrom, projectionTo as number) ||
            typeof delta.bytes !== 'string' ||
            typeof delta.projection !== 'string'
        )
            throw Error('Invalid source delta');
        const middle = fromBase64(delta.bytes);
        bytes = new Uint8Array(
            (from as number) + middle.length + base.bytes.length - (to as number),
        );
        bytes.set(base.bytes.subarray(0, from as number));
        bytes.set(middle, from as number);
        bytes.set(base.bytes.subarray(to as number), (from as number) + middle.length);
        const projection =
            base.projection.slice(0, projectionFrom as number) +
            delta.projection +
            base.projection.slice(projectionTo as number);
        if (bytes.length !== length || projection.length !== projectionLength)
            throw Error('Source delta length mismatch');
        item.source = toBase64(bytes);
        item.projection = projection;
        delete item.sourceDelta;
    }
    const snapshot = parseSnapshot(item);
    const name = item.sourceName;
    const held =
        typeof name === 'string'
            ? { name, bytes: bytes ?? fromBase64(snapshot.source), projection: snapshot.projection }
            : null;
    return { snapshot, held };
}

const request = (encoded: string, base: HeldSource | null, signal: AbortSignal) => ({
    method: 'POST',
    headers: {
        'Content-Type': 'application/json',
        ...(base ? { 'X-Litryn-Source': base.name } : {}),
    },
    body: encoded,
    signal,
});

async function send(wire: Wire, route: string, encoded: string, base: HeldSource | null) {
    const response = await reach(wire, route, request(encoded, base, wire.timeout(30000)));
    if (!response.ok) throw await refused(wire, response);
    return {
        ...withSource(await response.json(), base),
        serverTiming: response.headers.get('Server-Timing') ?? '',
    };
}

/** After a lost response, whether the identical request may be replayed: the session's state
 * shows the command's document at or past its sequence, or the document it opened. */
async function replayable(wire: Wire, route: string, body: Record<string, unknown>) {
    if (!['command', 'open', 'new', 'rename'].includes(route)) return false;
    // A lost response is not a failed commit. Read the high-water mark first, then request the
    // identical native replay receipt, never a new command ID.
    const response = await reach(wire, 'state', { signal: wire.timeout(5000) });
    if (!response.ok) return false;
    const state = parseSnapshot(await response.json());
    if (route === 'command')
        return (
            state.document === body.document &&
            BigInt(state.highWater) >= BigInt(String(body.sequence))
        );
    return BigInt(state.document) >= BigInt(String(body.document));
}

/** One tab's line to the host: its wire, clock and timing, and the source it holds. */
interface Line {
    readonly wire: Wire;
    readonly now: () => number;
    readonly stageTiming: StageTiming;
    held: HeldSource | null;
}

type Read = { snapshot: Snapshot; held: HeldSource | null; serverTiming: string };

/** The reply read from `start`, timed and observed, its source held for the next request. */
function received(
    line: Line,
    route: string,
    body: Record<string, unknown>,
    start: number,
    reply: Read,
) {
    if (reply.held) line.held = reply.held;
    const { snapshot } = reply,
        end = line.now(),
        identity = {
            document: snapshot.document,
            revision: snapshot.revision,
            roundTripMs: end - start,
        };
    if (route === 'command')
        line.stageTiming.command = { ...identity, kind: body.kind, cpuUs: snapshot.commandCpuUs };
    if (route === 'render') line.stageTiming.render = identity;
    observe(route, body, snapshot, { start, end, serverTiming: reply.serverTiming.slice(0, 256) });
    return snapshot;
}

/** One exchange's attempt: its reply read, the render it carries still arriving. Each has its own
 * 30 s deadline, as a command and its render request have. */
async function attempt(line: Line, encoded: string, base: HeldSource | null) {
    const { wire } = line,
        controller = new AbortController();
    let part = 0;
    const deadline = (stage: number) => {
        const signal = wire.timeout(30000);
        const expire = () => {
            if (part === stage) controller.abort(signal.reason);
        };
        signal.addEventListener('abort', expire, { once: true });
    };
    deadline(0);
    const response = await reach(wire, 'command', request(encoded, base, controller.signal));
    if (!response.ok) throw await refused(wire, response);
    const opened = await openExchange(response);
    part = 1;
    deadline(1);
    const command = withSource(opened.reply.reply, base);
    // The render's source replaces the reply's, which the page now holds. Its update has the
    // render's deadline again; one that does not arrive is null, and asked of `update.bin`.
    let update: Promise<CarriedUpdate | null> = Promise.resolve(null);
    const rest = async (): Promise<Read | null> => {
        try {
            const carried = await opened.rest();
            if (carried) {
                deadline(2);
                update = carried.update.then(
                    (u) => u,
                    () => null,
                );
                void update.then(() => (part = 3));
            }
            return (
                carried && {
                    ...withSource(carried.reply, command.held ?? base),
                    serverTiming: carried.serverTiming,
                }
            );
        } finally {
            part = 2;
        }
    };
    return {
        reply: { ...command, serverTiming: opened.reply.serverTiming },
        rest,
        update: () => update,
    };
}

/** A command's exchange: its reply, replayed identically when lost before it, then the render it
 * carries. */
async function exchangeOn(
    line: Line,
    encoded: string,
    body: Record<string, unknown>,
): Promise<Exchange> {
    const started = line.now();
    let answered;
    try {
        answered = await attempt(line, encoded, line.held);
    } catch (error) {
        if (!(await replayable(line.wire, 'command', body))) throw error;
        // The replay's reply is whole: the source named may be what was lost.
        answered = await attempt(line, encoded, null);
    }
    const reply = received(line, 'command', body, started, answered.reply),
        replied = line.now();
    const rendered = answered
        .rest()
        .then((carried) =>
            carried
                ? received(line, 'render', { revision: reply.revision }, replied, carried)
                : null,
        );
    // A session that stops at the reply (a refusal, a lost text) never reads the rest.
    rendered.catch(() => {});
    const update = rendered.then(
        () => answered.update(),
        () => null,
    );
    return { reply, rendered, update };
}

export function createTransport(
    deps: {
        readonly stageTiming: StageTiming;
        readonly lost: (cause: unknown) => Error;
        readonly stale: () => Error;
        /** The viewport's first page and its last plus one, 0 when not known (EDITOR_APP
         * "Protocol"): every request states them. */
        readonly viewport?: () => readonly [number, number];
    },
    runtime?: TransportRuntime,
): Transport {
    const page = runtime?.identity.page ?? crypto.randomUUID();
    const writer =
        runtime?.identity.writer ??
        (sessionStorage.getItem('litryn-writer') || crypto.randomUUID());
    if (!runtime) sessionStorage.setItem('litryn-writer', writer);
    const wire: Wire = {
        sendFetch: runtime?.fetch ?? ((...args: Parameters<typeof fetch>) => fetch(...args)),
        timeout: runtime?.timeout ?? ((ms: number) => AbortSignal.timeout(ms)),
        lost: deps.lost,
        stale: deps.stale,
    };
    const viewport = () => deps.viewport?.() ?? [0, 0];
    const line: Line = {
        wire,
        now: runtime?.now ?? (() => performance.now()),
        stageTiming: deps.stageTiming,
        held: null,
    };
    async function post(route: string, body: Record<string, unknown>): Promise<Snapshot> {
        const started = line.now();
        const encoded = JSON.stringify({ writer, page, viewport: viewport(), ...body });
        try {
            return received(
                line,
                route,
                body,
                started,
                await send(wire, route, encoded, line.held),
            );
        } catch (error) {
            if (!(await replayable(wire, route, body))) throw error;
            // The replay's reply is whole: the source named may be what was lost.
            return received(line, route, body, started, await send(wire, route, encoded, null));
        }
    }
    const exchange = (body: Record<string, unknown>) =>
        exchangeOn(line, JSON.stringify({ writer, page, viewport: viewport(), ...body }), body);
    return { page, writer, post, exchange };
}
