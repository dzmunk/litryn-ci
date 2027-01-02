// Choosing an object on the page (the Text tool's press, Escape in a frame's text) or from a list
// that names it (Review's Select Frame). A press while nothing typed is landing chooses at once;
// otherwise, and from a list always, the choice waits as a change does for what is typed or
// queued and for the reading at the session's revision (commands/object_pick.ts), then chooses
// what it names there. Nothing is refused for work in flight.
import { whyNot } from '../../commands/object_actions';
import type { ObjectPick } from '../../commands/object_pick';
import type { Registry } from '../../commands/registry';
import { objectKey } from '../../edits/geometry';
import { type CanvasObject, objectByKey } from '../../edits/object_change';
import { say, shown } from '../../messages/say';
import type { PublishingState } from '../../protocol';
import type { Events } from '../../state/events';

interface PickPorts {
    commands: Pick<Registry, 'run'>;
    events: Pick<Events, 'on'>;
    /** Typed input or a composition still landing on the page. */
    pending: () => boolean;
    /** Whether the graph read here is the source's and no change of it is on its way; pages still
     * being set are none. */
    settled: () => boolean;
    /** The graph read here, and a wait until it is the one at the session's revision. */
    graph: () => PublishingState | null;
    read: () => Promise<void>;
    /** Chooses `object` in the Select tool. */
    choose: (object: CanvasObject) => void;
    /** Says why a choice chose nothing. */
    say: (why: string) => void;
}

export function objectPicks(ports: PickPorts) {
    ports.events.on('object-pick', ({ key, done }) => {
        const picked = async () => {
            await ports.read();
            const graph = ports.graph();
            const object = graph && objectByKey(graph, key);
            if (!object) return say('canvas.object-gone');
            ports.choose(object);
            return '';
        };
        void picked().then(done, (error: unknown) => done(shown(error)));
    });
    /** Chooses what `pick` names once it is read: whether it did. */
    async function later(pick: ObjectPick) {
        const why = await whyNot(ports.commands.run('object.pick', pick));
        if (why) ports.say(why);
        return !why;
    }
    /** Chooses `object`, pressed on the graph read here: at once, or, while typed input lands or
     * is not yet read here, by its key once it is (a promise of whether it did). */
    function pick(object: CanvasObject | undefined): boolean | Promise<boolean> {
        if (!object) return false;
        if (ports.settled() && !ports.pending()) return (ports.choose(object), true);
        const key = objectKey(object);
        return later({ find: () => key, seen: ports.graph() });
    }
    /** Chooses the story or the page `id` with `take`, pressed on its row, drawn from the graph
     * `seen`: at once while that is the one read and nothing is on its way, else once that has
     * landed and the reading there has it. Whether it did. */
    async function row(
        list: 'stories' | 'pages',
        id: string,
        seen: PublishingState | null,
        take: (id: string) => void,
    ) {
        if (seen && seen === ports.graph() && ports.settled() && !ports.pending())
            return (take(id), true);
        return later({
            find: (graph) => (graph[list].some((o) => o.id === id) ? id : undefined),
            seen,
            take: async () => (await ports.read(), take(id), ''),
            page: list === 'pages',
        });
    }
    return { pick, later, row };
}
