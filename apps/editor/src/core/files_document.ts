// The files service's state and dependencies, and replacing or renaming the document, which
// Open, Save and the name field share (core/files.ts).
import type { ChangeSet } from '@codemirror/state';
import type { ActionEntry } from './visual_actions';
import type { Intent } from '../editor_ports';
import type { Snapshot } from '../protocol';
import type { Answers, HostFixed } from '../replies';
import { problemText } from './problem_names';
import { type MessageKind, refusal, say, shown } from '../messages/say';
import { base64Bytes } from '../edits/base64';
import { standing } from '../state/standing';

/** What the service reads and changes of the session, and asks of the views. */
export interface FilesDeps {
    /** The elements it is handed: the document's name field, the open picker, Extract Source. */
    readonly hosts: {
        readonly name: HTMLInputElement;
        readonly openFile: HTMLInputElement;
        readonly extractSource: HTMLElement;
    };
    readonly session: {
        current(): Snapshot | null;
        /** The lease's fixed part (core/session.ts `host`). */
        host(): HostFixed | null;
        busy(): boolean;
        querying(): boolean;
        setBusy(busy: boolean): void;
        /** Resolves once no request is in flight: a query, a render or completion, a command. */
        turn(): Promise<void>;
        /** The source not yet acknowledged. */
        pending(): readonly Intent[];
        /** Whether something given waits for its answer (core/session.ts). */
        giving(): boolean;
        /** Nothing more is sent: the connection is lost, or the session's answers do not agree. */
        lost(): boolean;
        /** As in SessionState. */
        unjoined(): Snapshot | null;
        unanswered(): { readonly text: string } | null;
        composing(): boolean;
        /** Drops queued source input that a replaced document makes meaningless. */
        discardPending(): void;
        post(route: string, body: Record<string, unknown>): Promise<Snapshot>;
        adopt(next: Snapshot, replaceSource?: boolean): void;
        command(kind: string, extra?: Record<string, unknown>): Promise<Snapshot | null>;
        sourceBarrier(): Promise<void>;
        captureProject(
            packing: () => void,
        ): Promise<{ snapshot: Snapshot; project: Answers['project-snapshot'] } | null>;
        scheduleRender(): void;
        pump(): Promise<void>;
    };
    /** Typing on the page that was interrupted before its caret came: kept for recovery. */
    readonly continuation: {
        recovery: string;
        recoveryActions: ActionEntry[];
        readonly unsent: { text: string; keys: boolean };
        /** Keys typed on the page not yet sent, while typing there goes on. */
        readonly active: boolean;
        readonly pending: number;
        readonly kept: { text: string; keys: boolean } | null;
        forgetKept(): void;
        leftOut(lacked: { text: string; keys: boolean }, document: string): void;
    };
    /** The source as the person sees it, a composition's draft included; and what makes it of the
     * session's with `pending`, where some of it waits behind something given (core/source.ts). */
    draft(): string;
    ahead(): ChangeSet | null;
    /** Another document begins to load in place of this one (core/load_caret.ts). */
    loadBegins(): void;
    retire(): void;
    checkpoint(snapshot: Snapshot): void;
    /** Shows a message (messages/say.ts): a refusal unless `kind` says otherwise. */
    message(text: string, kind?: MessageKind): void;
    status(): void;
}

/** The service's state and dependencies, as its functions take them. */
export interface Files {
    readonly deps: FilesDeps;
    saving: boolean;
    renaming: boolean;
}

export const bytes = base64Bytes;

export function download(data: Uint8Array, name: string) {
    const url = URL.createObjectURL(
        new Blob([new Uint8Array(data)], { type: 'application/octet-stream' }),
    );
    const a = document.createElement('a');
    a.href = url;
    a.download = name;
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 60000);
}

/** Why Open was refused, naming the file that was. */
async function openRefusal(next: Snapshot) {
    const file = next.refusedFile;
    if (file && next.refusalProblem)
        return say('files.open-refused-because', {
            file,
            problem: await problemText(next.refusalProblem),
        });
    if (file) return say('files.open-refused-file', { file });
    return say('files.open-refused');
}

/** Whether the document may be replaced: none is shown, source input waits or the person keeps
 * unsaved work refuse. */
function mayReplace({ deps }: Files, current: Snapshot | null): current is Snapshot {
    const { session, continuation } = deps;
    if (!current || session.pending().length || session.composing()) {
        deps.message(
            say(
                !current
                    ? 'editor.no-document'
                    : session.composing()
                      ? 'editor.composing'
                      : 'editor.still-updating',
            ),
        );
        return false;
    }
    return !(
        (continuation.kept || standing(current) === 'changed') &&
        !confirm(say('files.discard-changes'))
    );
}

export async function replaceDocument(
    f: Files,
    route: string,
    extra: Record<string, unknown> = {},
): Promise<Snapshot | null> {
    const { deps } = f;
    const { session } = deps;
    const asked = session.current();
    // A query, render, completion or command in flight (a Save's acknowledgement) is waited out:
    // the replacement is served after it (EDITOR_APP "Protocol"). Whether it may replace the
    // document, unsaved work asked about, is decided then, of the document as it stands, in the
    // same turn as it takes the session.
    while (session.querying() || session.busy()) await session.turn();
    const current = session.current();
    if (asked && current?.document !== asked.document) {
        deps.message(say('editor.changed-meanwhile'));
        return null;
    }
    if (!mayReplace(f, current)) return null;
    deps.loadBegins();
    session.setBusy(true);
    deps.status();
    try {
        const next = await session.post(route, {
            document: current.document,
            sequence: String(BigInt(current.highWater) + 1n),
            revision: current.revision,
            ...extra,
        });
        if (next.status) {
            session.adopt(next);
            deps.message(await openRefusal(next));
            return next;
        }
        deps.retire();
        session.discardPending();
        deps.continuation.forgetKept();
        session.adopt(next, true);
        // What was said of the document before goes with it.
        deps.message('');
        session.scheduleRender();
    } catch (error) {
        deps.message(shown(error));
    } finally {
        session.setBusy(false);
        deps.status();
        void session.pump();
    }
    return null;
}

/** The name as a filename: trimmed, with the source extension. */
function filename(value: string) {
    if (!value.trim()) throw refusal('files.name-empty');
    return value.trim().endsWith('.litryn') ? value.trim() : value.trim() + '.litryn';
}

export async function renameDocument(f: Files, value: string) {
    const { deps } = f;
    const { session } = deps;
    const documentId = session.current()?.document;
    if (!documentId || f.renaming) return;
    f.renaming = true;
    try {
        await session.sourceBarrier();
        const current = session.current();
        if (current?.document !== documentId) throw refusal('editor.changed-meanwhile');
        const name = filename(value);
        if (name === current.name) return;
        const next = await session.post('rename', {
            document: documentId,
            revision: current.revision,
            nameVersion: current.nameVersion,
            name,
        });
        const named = session.current();
        if (named?.document !== documentId) return;
        // Metadata acknowledgement cannot replace a newer source presentation.
        named.name = next.name;
        named.nameVersion = next.nameVersion;
        deps.checkpoint(named);
        deps.hosts.name.value = named.name;
        deps.status();
        // The name field shows the new name; what it did not change is not seen.
        deps.message(say('files.renamed'), 'confirmation');
    } catch (error) {
        deps.message(shown(error));
    } finally {
        f.renaming = false;
    }
}
