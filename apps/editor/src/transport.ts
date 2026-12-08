import type { EditorPorts } from './editor_ports';
import type { Snapshot } from './protocol';
import { parseSnapshot } from './protocol';

// Owns the writer/page transport identity and exact request replay.
// Foreign access is restricted to these explicit application ports.
export interface TransportRuntime {
    identity: { page: string; writer: string };
    fetch: typeof fetch;
    now: () => number;
    timeout: (milliseconds: number) => AbortSignal;
}
export function createTransport(
    ports: Pick<EditorPorts, 'stageTiming'>,
    runtime?: TransportRuntime,
): Pick<EditorPorts, 'page' | 'writer' | 'post'> {
    const page = runtime?.identity.page ?? crypto.randomUUID();
    const writer =
        runtime?.identity.writer ??
        (sessionStorage.getItem('litryn-writer') || crypto.randomUUID());
    if (!runtime) sessionStorage.setItem('litryn-writer', writer);
    const sendFetch = runtime?.fetch ?? ((...args: Parameters<typeof fetch>) => fetch(...args));
    const now = runtime?.now ?? (() => performance.now());
    const timeout = runtime?.timeout ?? ((ms: number) => AbortSignal.timeout(ms));
    async function post(route: string, body: Record<string, unknown>): Promise<Snapshot> {
        const started = now();
        const finish = (reply: Snapshot) => {
            const identity = {
                document: reply.document,
                revision: reply.revision,
                roundTripMs: now() - started,
            };
            if (route === 'command')
                ports.stageTiming.command = {
                    ...identity,
                    kind: body.kind,
                    cpuUs: reply.commandCpuUs,
                };
            if (route === 'render') ports.stageTiming.render = identity;
            return reply;
        };
        const encoded = JSON.stringify({ writer, page, ...body });
        const send = async () => {
            const response = await sendFetch(route, {
                method: 'POST',
                headers: { 'Content-Type': 'application/json' },
                body: encoded,
                signal: timeout(30000),
            });
            if (!response.ok) throw Error((await response.text()).slice(0, 512));
            return parseSnapshot(await response.json());
        };
        try {
            return finish(await send());
        } catch (error) {
            if (!['command', 'open', 'new', 'rename'].includes(route)) throw error;
            // A lost response is not a failed commit. Read the high-water mark first,
            // then request the identical native replay receipt, never a new command ID.
            const response = await sendFetch('state', { signal: timeout(5000) });
            if (!response.ok) throw error;
            const state = parseSnapshot(await response.json());
            if (
                route === 'command' &&
                (state.document !== body.document ||
                    BigInt(state.highWater) < BigInt(String(body.sequence)))
            )
                throw error;
            if (route !== 'command' && BigInt(state.document) < BigInt(String(body.document)))
                throw error;
            return finish(await send());
        }
    }
    return { page, writer, post };
}
