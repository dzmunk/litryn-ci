// Show in Source and Show on Page: the worker maps the page's selection to its exact source
// range, or the source selection to its place on the page; generated material and ambiguous
// placements have none. The place shown is the result: nothing else is said.
import { revealInText } from './text_object_commands';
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

/** Shows the mapped place: the source range selected, or the page's selection moved; false when
 * that place is on a page still pending. */
async function showMapped(context: CommandContext, visual: boolean, result: Snapshot) {
    const { services } = context;
    const preview = () => services.publication.frame.contentWindow?.litrynPreview;
    const selected = result.postSelection!;
    // The place was found in the publication the session holds; one adopted as it was asked (a
    // completion of pending pages) may still be on its way to the page: it is shown once there.
    if (!visual && result.reveal && preview()?.identity.publication !== result.reveal[4])
        await services.session.settled();
    const p = preview();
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
        if (p.revealSelection(p.publication, story, from, to)) return true;
        // Its place is on a page still pending (PUBLISHING "Pending pages"): shown once complete.
        if (p.pendingPages?.()) return false;
        throw refusal('editor.changed-meanwhile');
    } else if (result.reveal) throw refusal('editor.changed-meanwhile');
    return true;
}

async function ask(context: CommandContext, visual: boolean) {
    const { services } = context;
    const { session, input } = services;
    const found = revealTarget(context, visual);
    if (!found) {
        context.notify(say('reveal.select-first'));
        return true;
    }
    const { target, component } = found;
    const selected = services.source.selection();
    const { document, revision } = session.current!;
    input.formatKey = '';
    services.showFormats({ state: 'busy' });
    const result = await session.ask(
        () =>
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
        { document, revision },
    );
    const current = session.current!;
    if (
        current.document !== document ||
        current.revision !== revision ||
        session.pending.length ||
        services.source.composing
    )
        return true;
    if (result.status || !result.postSelection) {
        // A place on a page still pending has no stop yet: the page the reply names is asked for,
        // else every page is completed, then the place asked again.
        const p = services.publication.frame.contentWindow?.litrynPreview;
        if (!visual && typeof result.revealPage === 'number') return result.revealPage;
        if (!visual && p?.pendingPages?.()) return false;
        context.notify(say(visual ? 'reveal.no-source' : 'reveal.no-page'));
        return true;
    }
    return await showMapped(context, visual, result);
}

/** Show in Source (`visual`) or Show on Page. Show in Source shows a selected object's
 * declaration first, when an object is selected. Show on Page to a page still pending asks for
 * the page the reply names (else completes every page) first, then asks again. */
export async function reveal(context: CommandContext, visual: boolean) {
    const { services } = context;
    if (visual && (revealInText(context) || services.revealSubject())) return;
    const blocked = await settle(services, 'page');
    if (blocked) return context.notify(blocked);
    try {
        const first = await ask(context, visual);
        if (first === true) return;
        if (typeof first === 'number') await services.session.askPage(first);
        else {
            const whole = await settle(services, 'whole');
            if (whole) return context.notify(whole);
        }
        if ((await ask(context, visual)) !== true) throw refusal('editor.changed-meanwhile');
    } catch (error) {
        context.notify(shown(error));
    } finally {
        void services.input.refreshFormats();
    }
}
