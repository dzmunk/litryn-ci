// Choosing an object on the page or from a list that names it (a press on the page while typed
// text lands, Review's Select Frame), a page from its row in Pages, or a story's controls from its
// row in Advanced publication, waits, as a change does (pressed.ts), for what is typed or queued
// and for the reading at the session's revision, then chooses what it names there. One gone by
// then is said to be gone; a key that may name another object now is refused, never guessed.
import { Refusal, refusal, say } from '../messages/say';
import type { PublishingState } from '../protocol';
import { pressedGraph } from './pressed';
import { change, currentGraph } from './property_commands';
import type { CommandContext } from './registry';

/** What is chosen: the key `find` names on the graph at the session's revision; with `seen`,
 * the graph a press named it on. `take` chooses it (why not, or ''): an object on the page unless
 * given; `page` says it is a page. */
export type ObjectPick = {
    find: (graph: PublishingState) => string | undefined;
    seen?: PublishingState | null;
    take?: (key: string) => Promise<string>;
    page?: boolean;
};

export function pickRead(context: CommandContext, { find, seen, take, page }: ObjectPick) {
    const document = context.services.session.current?.document ?? '';
    return change(context, async () => {
        const key = find(await currentGraph(context, document));
        if (!key) throw refusal(page ? 'publishing.page-gone' : 'canvas.object-gone');
        if (seen !== undefined) await pressedGraph(context, document, [key], seen);
        const why = take
            ? await take(key)
            : await new Promise<string>((done) => {
                  if (!context.events.emit('object-pick', { key, done }))
                      done(say('editor.no-document'));
              });
        if (why) throw new Refusal(why);
    });
}
