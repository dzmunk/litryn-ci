// Schema reads wait for the queue to become idle. A retry belongs to the same
// request as the failed read, so dismissal cancels both scheduled and in-flight work.
import { emptySchema, parseCommandSchema } from '../../edits/command_schema';
import type { CompletionHost } from './completion_loader';

type SchemaHost = Pick<CompletionHost, 'query' | 'identity'>;

export function createSchema(host: SchemaHost, reopen: () => void) {
    let schema = emptySchema;
    let identity: string | null = null;
    let timer: ReturnType<typeof setTimeout> | undefined;
    let pending: object | undefined;

    function dismiss() {
        clearTimeout(timer);
        timer = undefined;
        pending = undefined;
    }
    function refresh() {
        const current = host.identity();
        if (!current || current === identity) return dismiss();
        if (timer !== undefined) return;
        const request = {};
        pending = request;
        timer = setTimeout(async () => {
            timer = undefined;
            const asked = host.identity();
            if (!asked || asked === identity) return dismiss();
            let reply;
            try {
                reply = await host.query();
            } catch {
                // A source edit or another query can take the slot first.
            }
            if (request !== pending) return;
            if (!reply?.commandSchema || asked !== host.identity()) return refresh();
            pending = undefined;
            try {
                schema = parseCommandSchema(reply.commandSchema);
            } catch {
                // A malformed answer cannot be repaired by polling the same revision.
                return;
            }
            identity = asked;
            reopen();
        }, 60);
    }
    return {
        get schema() {
            return schema;
        },
        refresh,
        dismiss,
    };
}
