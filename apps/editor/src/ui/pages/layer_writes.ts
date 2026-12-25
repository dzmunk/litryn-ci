// What Layers writes runs a command, by the one rule (commands/object_actions.ts): a verb on its
// rows, or a change by the keys it names (a form, a drag, Convert to Path, a use's inputs).
import { whyNot } from '../../commands/object_actions';
import type { Registry } from '../../commands/registry';
import type { PublishingChange, PublishingState } from '../../protocol';

export interface LayerWritePorts {
    commands: Pick<Registry, 'run'>;
    /** Says on the page's line why a change did nothing ('': it did something). */
    pageSays: (why: string) => void;
}

export function layerWrites(ports: LayerWritePorts) {
    /** Command `id` given `arg`: why it did nothing, or '', said on the page's line. */
    async function write(id: string, arg: object) {
        const why = await whyNot(ports.commands.run(id, arg));
        ports.pageSays(why);
        return why;
    }
    /** A change by the keys it names, read on `seen`: refused, it says why on the page's line,
     * and gives `refused` (what the value asked takes, said where it was asked) when given. */
    const change = async (
        asked: PublishingChange,
        seen: PublishingState | null,
        refused?: string,
    ) => {
        const why = await write('object.change', { asked, seen });
        return why && (refused ?? why);
    };
    return { write, change };
}
