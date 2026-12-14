// The editor's messages (docs/EDITOR_APP.md "Messages"): each text by its key in the
// catalogue (apps/editor/messages/, written into catalogue.ts by tools/catalogue.py), its
// placeholders filled. A refusal the person reads is thrown as a Refusal; any other error is the
// editor's own fault, shown as one plain text while its detail goes to the console.
import { MESSAGES, type MessageValues } from './catalogue.ts';

export type MessageKey = keyof typeof MESSAGES;

/** The kinds of message with a sentence: a refusal stands beside the place it concerns, a
 * confirmation in the status bar. Progress is the status bar's indicator, and the document's
 * problems are the Problems panel's. */
export type MessageKind = 'refusal' | 'confirmation';

type Values<K extends MessageKey> = keyof MessageValues[K] extends never ? [] : [MessageValues[K]];

/** The message `key`, its placeholders filled from `values`. */
export function say<K extends MessageKey>(key: K, ...values: Values<K>): string {
    const filled = values[0] as Record<string, string | number> | undefined;
    return (MESSAGES[key] as string).replace(/\{([a-z][a-z0-9-]*)\}/g, (_, name: string) =>
        String(filled?.[name] ?? ''),
    );
}

/** A refusal the person reads: its text is a catalogue message. */
export class Refusal extends Error {
    override name = 'Refusal';
}

/** The refusal `key`, to throw. */
export function refusal<K extends MessageKey>(key: K, ...values: Values<K>): Refusal {
    return new Refusal(say(key, ...values));
}

/** A request that got no answer: the connection to the document failed, and whether the request
 * arrived is unknown. The person reads that the connection was lost; it is not the editor's
 * fault. */
export class ConnectionLost extends Refusal {
    override name = 'ConnectionLost';
    constructor(cause: unknown) {
        super(say('editor.connection-lost'), { cause });
    }
}

/** Reports `error` to the console when it is the editor's own fault (not a refusal). */
export function fault(error: unknown) {
    if (!(error instanceof Refusal)) console.error(error);
}

/** What the person reads for `error`: a refusal's own text, else that the editor failed. */
export function shown(error: unknown): string {
    if (error instanceof Refusal) return error.message;
    fault(error);
    return say('editor.fault');
}
