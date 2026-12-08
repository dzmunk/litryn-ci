// Show in Source and Show on Page: the worker maps the page's selection to its exact source
// range, or the source selection to its place on the page; generated material and ambiguous
// placements have none. The place shown is the result: nothing else is said.
import { refusal, say, shown } from '../messages/say';
import type { Snapshot } from '../protocol';
import type { CommandContext } from './registry';
import { settle } from './settle';

/** The page's selection as a reveal target, or the source's. */
function revealTarget({ services }: CommandContext, visual: boolean) {
    const p = services.publication.frame.contentWindow?.litrynPreview;
    const editTarget = visual ? p?.commandSelection(p.publication) : null;
    const target = visual
        ? editTarget || p?.inspectionSelection(p.publication)
        : (Array(10).fill('0') as string[]);
    return target ? { target, component: visual && !editTarget } : null;
}

/** Shows the mapped place: the source range selected, or the page's selection moved. */
function showMapped(context: CommandContext, visual: boolean, result: Snapshot) {
    const { services } = context;
    const p = services.publication.frame.contentWindow?.litrynPreview;
    const selected = result.postSelection!;
    if (visual) {
        services.showSource();
        services.source.show(selected.from, selected.to);
        services.source.focus();
        services.usePane('source');
    } else if (result.reveal && p && p.identity.publication === result.reveal[4]) {
        // The page takes the keyboard before the source pane opens, so Source never holds it
        // meanwhile (its focus would make it the pane in use, and its range the selection).
        services.usePane('document');
        services.showSource();
        const [story, from, to] = result.reveal.slice(7) as [string, string, string];
        if (!p.revealSelection(p.publication, story, from, to))
            throw refusal('editor.changed-meanwhile');
    }
}

async function ask(context: CommandContext, visual: boolean) {
    const { services } = context;
    const { session, input } = services;
    const found = revealTarget(context, visual);
    if (!found) return context.notify(say('reveal.select-first'));
    const { target, component } = found;
    const selected = services.source.selection();
    const { document, revision } = session.current!;
    input.formatKey = '';
    services.showFormats({ state: 'busy' });
    const result = await session.ask(() =>
        services.post('reveal', {
            document,
            revision,
            kind: 'format',
            visual,
            component,
            target,
            from: selected.from,
            to: selected.to,
            wrapper: 0,
            state: 0,
        }),
    );
    const current = session.current!;
    if (
        current.document !== document ||
        current.revision !== revision ||
        session.pending.length ||
        services.source.composing
    )
        return;
    if (result.status || !result.postSelection)
        return context.notify(say(visual ? 'reveal.no-source' : 'reveal.no-page'));
    showMapped(context, visual, result);
}

/** Show in Source (`visual`) or Show on Page. Show in Source shows a selected object's
 * declaration first, when an object is selected. */
export async function reveal(context: CommandContext, visual: boolean) {
    const { services } = context;
    if (visual && services.revealSubject()) return;
    const blocked = await settle(services, visual ? 'page' : 'whole');
    if (blocked) return context.notify(blocked);
    try {
        await ask(context, visual);
    } catch (error) {
        context.notify(shown(error));
    } finally {
        void services.input.refreshFormats();
    }
}
