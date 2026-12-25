// A finite checked batch, not an atomic multi-command transaction. Every command
// keeps its caller-supplied document/revision/sequence and the engine's receipt.
import { Buffer } from 'buffer';
// A batch of any size and length (DEVELOPMENT "No artificial limits"); its JSON is read whole.
const MAX = Number.MAX_SAFE_INTEGER;
export function sourceDifference(before, after) {
    let start = 0,
        end = before.length,
        next = after.length;
    while (start < end && start < next && before[start] === after[start]) start++;
    while (end > start && next > start && before[end - 1] === after[next - 1]) {
        end--;
        next--;
    }
    return {
        start,
        remove: end - start,
        insert: Buffer.from(after.subarray(start, next)).toString('base64'),
    };
}
export async function executeBatch(engine, bytes) {
    if (!(bytes instanceof Uint8Array) || bytes.length > MAX)
        throw Error('Automation JSON byte limit');
    const batch = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
    if (
        !batch ||
        Object.keys(batch).sort().join(',') !== 'commands,version' ||
        batch.version !== 1 ||
        !Array.isArray(batch.commands) ||
        !batch.commands.length ||
        batch.commands.some((c) => !c || Object.keys(c).sort().join(',') !== 'command,expected')
    )
        throw Error('Invalid checked automation batch');
    if (batch.commands.some((item) => item.command?.kind === 'trust'))
        throw Error('Automation batches cannot grant trust');
    const before = await engine.snapshot(),
        results = [];
    let failure = null;
    for (const item of batch.commands) {
        try {
            // Reveal observes: a source range proved against the current publication.
            if (item.command?.kind === 'reveal') {
                const { document, revision } = item.expected ?? {};
                const { from, to } = item.command;
                // Proof needs the current publication; composing changes no source. The query
                // answers with its status and target alone: the state is the composition's.
                const state = await engine.compose({ document, revision });
                const { status, target } = await engine.selection(
                    { document, revision },
                    { from, to },
                );
                results.push({
                    document: state.document,
                    revision: state.revision,
                    history: state.history,
                    status,
                    committed: false,
                    derivedStatus: state.result.derivedStatus,
                    replayed: false,
                    target,
                });
                continue;
            }
            const state = await engine.mutate(item.expected, item.command);
            results.push({
                document: state.document,
                revision: state.revision,
                history: state.history,
                ...state.result,
            });
            if (state.result.status) {
                const reason = state.result.fit
                    ? `: ${state.result.fit.outcome}`
                    : state.result.treeRefusal
                      ? `: ${state.result.treeRefusal}`
                      : '';
                failure = `Command ${results.length} refused (${state.result.status}${reason})`;
                break;
            }
        } catch (error) {
            failure = `Command ${results.length + 1}: ${error.message}`;
            break;
        }
    }
    const after = await engine.snapshot();
    return {
        version: 1,
        requested: batch.commands.length,
        results,
        failure,
        document: after.document,
        revision: after.revision,
        source: after.source,
        difference: sourceDifference(before.source, after.source),
    };
}
