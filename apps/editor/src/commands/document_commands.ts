// The commands that act on the document through the session: each waits for typed input to
// land, never refusing because of it, and is refused only while a character is being composed
// (EDITOR_APP "Typing and Undo").
import { say } from '../messages/say';
import type { CommandContext, CommandSpec } from './registry';
import type { CommandServices } from './services';
import { settle } from './settle';

type Run = (context: CommandContext) => unknown;

/** Why a document command cannot run, or null once typed input has landed. A command that
 * changes layout or settings (`settled`) also waits for the session to answer, and for the page
 * to show the result when the page has the keyboard: its caret is the place it acts on. */
export async function admit(services: CommandServices, settled = false) {
    const { source, publication } = services;
    if (
        source.composing ||
        publication.frame.contentWindow?.litrynPreview?.observe().input?.hasIntent
    )
        return say('editor.composing');
    return settle(services, !settled ? 'input' : services.onPage() ? 'page' : 'queue');
}

/** `run` once `admit` lets it. */
export const guarded =
    (run: Run, settled = false) =>
    async (context: CommandContext) => {
        const refused = await admit(context.services, settled);
        if (refused) return void context.notify(refused);
        await run(context);
    };

/** A document command of the application scope. */
export const documentCommand = (
    id: string,
    label: string,
    run: Run,
    options: Partial<CommandSpec> = {},
): CommandSpec => ({ id, label, scope: 'application', run: guarded(run), ...options });

/** Retry Connection, or take the session over from another tab. */
export async function reconnect(context: CommandContext, takeover: boolean) {
    const { services } = context;
    if (services.source.ready) return context.notify(say('session.reload-to-reconnect'));
    await services.session.connect(takeover);
}

/** Find, or Find and Replace: on the page while it holds the keyboard (its own find bar, over
 * the pages), else in the source pane. */
export function find({ services, events }: CommandContext, replace: boolean) {
    if (services.onPage() && services.session.current && events.emit('open-page-find', replace))
        return;
    if (!services.sourceOpen()) services.showSource();
    services.source.focus();
    services.source.find(replace);
}

/** A new blank document from the New dialog; it opens on the canvas, where its story has a
 * caret. */
export async function newDocument({ services, events }: CommandContext) {
    events.emit('close-dialog', 'new-publication');
    const previous = services.session.current?.document;
    services.caretOnNewDocument();
    await services.files.replaceDocument('new', {});
    const current = services.session.current;
    if (current && current.document !== previous) services.hideSource();
}

/** Retry: a render of the current source, when the queue lets it start. */
export async function render({ services }: CommandContext) {
    services.session.wantedRender = true;
    await services.session.pump();
}
