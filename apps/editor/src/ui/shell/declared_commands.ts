// The commands the document and its libraries declare, with their inputs, for the close names a
// Problems row offers for a call to no command or an option its command does not take
// (edits/close_names.ts): asked of the session once a revision, while a problem may name one and
// the session is idle (it answers only then), again at a later drawing when a reply was refused;
// the list is drawn again when they arrive.
import type { EditorPorts } from '../../editor_ports';
import { declaredIn, type DeclaredCommand } from '../../edits/close_names';
import { parseCommandSchema } from '../../edits/completion';
import {
    UNKNOWN_COMMAND,
    UNKNOWN_COMMAND_VALUE,
    UNKNOWN_OPTION,
    VALUE_KIND,
} from '../../edits/problem_fixes';
import { Refusal, say } from '../../messages/say';

const asking = new Set([UNKNOWN_COMMAND, UNKNOWN_COMMAND_VALUE, UNKNOWN_OPTION, VALUE_KIND]);
const stillUpdating = (reason: unknown) =>
    reason instanceof Refusal && reason.message === say('editor.still-updating');

/** The declared commands now, none until the session has said them; `redraw` runs when they
 * arrive. */
export function declaredCommands(
    ports: Pick<
        EditorPorts,
        | 'current'
        | 'busy'
        | 'querying'
        | 'pending'
        | 'disconnected'
        | 'sourceComposition'
        | 'queryCommandSchema'
    >,
    redraw: () => void,
): () => readonly DeclaredCommand[] {
    // The revision answered, and the one asked while its reply is awaited.
    let declared = { key: '', commands: [] as readonly DeclaredCommand[] },
        asked = '';
    const idle = () =>
        !ports.busy &&
        !ports.querying &&
        !ports.pending.length &&
        !ports.disconnected &&
        !ports.sourceComposition;
    const keyOf = () => {
        const c = ports.current;
        return c ? `${c.document}:${c.revision}:${c.libraryGeneration}` : '';
    };
    // The revision's reply, its schema or none; a refused one leaves it to be asked again.
    function answered(key: string, schema: string | null | undefined, refused = false) {
        asked = '';
        if (refused || keyOf() !== key) return;
        let commands: readonly DeclaredCommand[] = [];
        try {
            if (schema) commands = declaredIn(parseCommandSchema(schema));
        } catch {
            // A malformed schema declares nothing the rows can offer.
        }
        declared = { key, commands };
        if (commands.length) redraw();
    }
    return () => {
        const key = keyOf();
        const asks = ports.current?.problems?.some((p) => asking.has(p.code));
        if (key && asks && declared.key !== key && asked !== key && idle()) {
            asked = key;
            ports.queryCommandSchema().then(
                (reply) => answered(key, reply.commandSchema),
                // Refused because the session was no longer idle, the next drawing asks
                // again; any other failure is the revision's answer, none.
                (error) => answered(key, null, stillUpdating(error)),
            );
        }
        return declared.key === key ? declared.commands : [];
    };
}
