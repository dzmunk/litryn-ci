import { readWithDeadline, type Schedule } from './deadline';
import type { StageTiming } from './core/stage_timing';
import { type CarriedUpdate, openExchange } from './exchange';
import type { Snapshot } from './protocol';
import { parseSnapshot } from './protocol';
import { type HeldSource, withSource } from './source_delta';

// The transport service: the writer and page identity of this tab and exact request replay
// (EDITOR_APP "Ownership and commit boundary"). It times the session's commands and renders, and
// reads a typed command's one exchange (EDITOR_APP "Rendering ahead").
interface TransportRuntime {
    identity: { page: string; writer: string };
    fetch: typeof fetch;
    now: () => number;
    schedule?: Schedule;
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
/** One request the page sent, for a browser test's failure record (`litrynRequestRing`, which the
 * test sets to an array): its route and kind, the revision it names, when it was sent, and when
 * and with which revision it was answered, or that it failed. None while it is in flight. */
type RequestRecord = {
    route: string;
    kind?: unknown;
    revision?: unknown;
    sent: number;
    answered?: number;
    answeredRevision?: string;
    failed?: true;
};
declare global {
    // eslint-disable-next-line no-var
    var litrynExchangeObservations: (ExchangeObservation[] & { overflow?: true }) | undefined;
    // eslint-disable-next-line no-var
    var litrynRequestRing: RequestRecord[] | undefined;
}

/** Notes a request sent at `sent` in the ring, when a test keeps one: its last 64. */
function noted(route: string, body: Record<string, unknown>, sent: number) {
    const ring = globalThis.litrynRequestRing;
    if (!Array.isArray(ring)) return null;
    const record: RequestRecord = { route, kind: body.kind, revision: body.revision, sent };
    ring.push(record);
    if (ring.length > 64) ring.splice(0, ring.length - 64);
    return record;
}

/** Notes how the request `record` ended: answered at `at`, by `reply` or by a failure. */
function ended(record: RequestRecord | null, at: number, reply: Snapshot | null) {
    if (!record) return;
    record.answered = at;
    if (reply) record.answeredRevision = reply.revision;
    else record.failed = true;
}
function observe(
    route: string,
    body: Record<string, unknown>,
    reply: Snapshot,
    times: { start: number; end: number; serverTiming: string },
) {
    const records = globalThis.litrynExchangeObservations;
    if (!Array.isArray(records)) return;
    // The 80-event typing probe also sees renders and property queries for each edit.
    // Tell the observer when its last record can no longer identify the final reply.
    if (records.length >= 1024) {
        records.overflow = true;
        return;
    }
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
    readonly schedule?: Schedule;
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

const request = (encoded: string, base: HeldSource | null, signal: AbortSignal) => ({
    method: 'POST',
    headers: {
        'Content-Type': 'application/json',
        ...(base ? { 'X-Litryn-Source': base.name } : {}),
    },
    body: encoded,
    signal,
});

function send(wire: Wire, route: string, encoded: string, base: HeldSource | null) {
    return readWithDeadline(
        30000,
        async (signal) => {
            const response = await reach(wire, route, request(encoded, base, signal));
            if (!response.ok) throw await refused(wire, response);
            return {
                ...withSource(await response.json(), base),
                serverTiming: response.headers.get('Server-Timing') ?? '',
            };
        },
        wire.schedule,
    );
}

/** After a lost response, whether the identical request may be replayed: the session's state
 * shows the command's document at or past its sequence, or the document it opened. */
async function replayable(wire: Wire, route: string, body: Record<string, unknown>) {
    if (!['command', 'open', 'new', 'rename'].includes(route)) return false;
    // A lost response is not a failed commit. Read the high-water mark first, then request the
    // identical native replay receipt, never a new command ID.
    return readWithDeadline(
        5000,
        async (signal) => {
            const response = await reach(wire, 'state', { signal });
            if (!response.ok) return false;
            const state = parseSnapshot(await response.json());
            if (route === 'command')
                return (
                    state.document === body.document &&
                    BigInt(state.highWater) >= BigInt(String(body.sequence))
                );
            return BigInt(state.document) >= BigInt(String(body.document));
        },
        wire.schedule,
    );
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
    let stream: ReturnType<typeof openExchange> | undefined;
    const part = async <T>(read: () => Promise<T>) => {
        try {
            return await readWithDeadline(30000, read, wire.schedule, controller);
        } catch (error) {
            await stream?.close();
            throw error;
        }
    };
    const { opened, reply } = await part(async () => {
        const response = await reach(wire, 'command', request(encoded, base, controller.signal));
        if (!response.ok) throw await refused(wire, response);
        stream = openExchange(response);
        const first = await stream.reply();
        return {
            opened: stream,
            reply: { ...withSource(first.reply, base), serverTiming: first.serverTiming },
        };
    });
    let update: Promise<CarriedUpdate | null> = Promise.resolve(null);
    const rest = async (): Promise<Read | null> => {
        const render = await part(async () => {
            const carried = await opened.render();
            if (!carried) return null;
            return {
                ...withSource(carried.reply, reply.held ?? base),
                serverTiming: carried.serverTiming,
            };
        });
        // A missing update leaves the render valid. Ask update.bin instead.
        if (render) update = part(opened.update).catch(() => null);
        return render;
    };
    return { reply, rest, update: () => update };
}

/** The render a command's exchange carries after its `reply`, read from `replied`; null when it
 * carries none. */
function carriedRender(
    line: Line,
    rest: Promise<Read | null>,
    reply: Snapshot,
    replied: number,
): Promise<Snapshot | null> {
    const asked = { revision: reply.revision },
        record = noted('render', asked, replied);
    return rest.then(
        (carried) => {
            const read = carried ? received(line, 'render', asked, replied, carried) : null;
            ended(record, line.now(), read ?? reply);
            return read;
        },
        (error) => {
            ended(record, line.now(), null);
            throw error;
        },
    );
}

/** A command's exchange: its reply, replayed identically when lost before it, then the render it
 * carries. */
async function exchangeOn(
    line: Line,
    encoded: string,
    body: Record<string, unknown>,
): Promise<Exchange> {
    const started = line.now(),
        record = noted('command', body, started);
    let answered;
    try {
        try {
            answered = await attempt(line, encoded, line.held);
        } catch (error) {
            if (!(await replayable(line.wire, 'command', body))) throw error;
            // The replay's reply is whole: the source named may be what was lost.
            answered = await attempt(line, encoded, null);
        }
    } catch (error) {
        ended(record, line.now(), null);
        throw error;
    }
    const reply = received(line, 'command', body, started, answered.reply),
        replied = line.now();
    ended(record, replied, reply);
    const rendered = carriedRender(line, answered.rest(), reply, replied);
    // A session that stops at the reply (a refusal, a lost text) never reads the rest.
    rendered.catch(() => {});
    const update = rendered.then(
        () => answered.update(),
        () => null,
    );
    return { reply, rendered, update };
}

/** One request and its answer, replayed identically when its answer was lost. */
async function posted(
    line: Line,
    route: string,
    body: Record<string, unknown>,
    encoded: string,
): Promise<Snapshot> {
    const { wire } = line,
        started = line.now(),
        record = noted(route, body, started);
    let reply: Snapshot | null = null;
    try {
        reply = received(line, route, body, started, await send(wire, route, encoded, line.held));
    } catch (error) {
        if (!(await replayable(wire, route, body))) {
            ended(record, line.now(), null);
            throw error;
        }
        // The replay's reply is whole: the source named may be what was lost.
        try {
            reply = received(line, route, body, started, await send(wire, route, encoded, null));
        } finally {
            ended(record, line.now(), reply);
        }
        return reply;
    }
    ended(record, line.now(), reply);
    return reply;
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
        schedule: runtime?.schedule,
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
    const post = (route: string, body: Record<string, unknown>) =>
        posted(line, route, body, JSON.stringify({ writer, page, viewport: viewport(), ...body }));
    const exchange = (body: Record<string, unknown>) =>
        exchangeOn(line, JSON.stringify({ writer, page, viewport: viewport(), ...body }), body);
    return { page, writer, post, exchange };
}
