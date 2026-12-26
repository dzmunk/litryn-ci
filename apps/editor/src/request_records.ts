// The page's records of the requests it sends, for the tests that opt in (EDITOR_APP "Testing"):
// each answer the transport read (`litrynExchangeObservations`) and the last requests sent with how
// each ended (`litrynRequestRing`). Scalars only: no source, no publication.
import type { Snapshot } from './protocol';
import type { Described } from './replies';

/** One answer the transport read, for a test that opts in (`litrynExchangeObservations`):
 * scalars only, no source or publication; a query's names only what it describes. A render an
 * exchange carried starts when its command's reply arrived. */
type ExchangeObservation = {
    route: string;
    start: number;
    end: number;
    kind?: unknown;
    sequence?: unknown;
    requestRevision?: unknown;
    document: string;
    revision: string;
    highWater?: string;
    cursor?: number;
    steps?: number;
    artifact?: { publication: string; generation: string } | null;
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
export function noted(route: string, body: Record<string, unknown>, sent: number) {
    const ring = globalThis.litrynRequestRing;
    if (!Array.isArray(ring)) return null;
    const record: RequestRecord = { route, kind: body.kind, revision: body.revision, sent };
    ring.push(record);
    if (ring.length > 64) ring.splice(0, ring.length - 64);
    return record;
}

/** Notes how the request `record` ended: answered at `at`, by `reply` or by a failure. */
export function ended(record: RequestRecord | null, at: number, reply: Described | null) {
    if (!record) return;
    record.answered = at;
    if (reply) record.answeredRevision = reply.revision;
    else record.failed = true;
}
export function observe(
    route: string,
    body: Record<string, unknown>,
    reply: Snapshot | Described,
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
        ...('highWater' in reply
            ? {
                  highWater: reply.highWater,
                  cursor: reply.cursor,
                  steps: reply.steps,
                  artifact: reply.artifact && {
                      publication: reply.artifact.publication,
                      generation: reply.artifact.generation,
                  },
                  commandCpuUs: reply.commandCpuUs,
                  usage: reply.usage,
              }
            : {}),
    });
}
