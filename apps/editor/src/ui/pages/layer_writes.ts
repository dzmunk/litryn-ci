// What Layers writes runs a command, by the one rule (commands/object_actions.ts): a verb on its
// rows, or a change by the keys it names (a form, a drag, Convert to Path, a use's inputs).
import { whyNot } from '../../commands/object_actions';
import { say } from '../../messages/say';
import type { Registry } from '../../commands/registry';
import type { PublishingChange, PublishingState } from '../../protocol';

export interface LayerWritePorts {
    commands: Pick<Registry, 'run'>;
}

export function layerWrites(ports: LayerWritePorts) {
    const write = (id: string, arg: object, aloud = true) =>
        whyNot(ports.commands.run(id, arg, aloud));
    /** A field with its own refusal line reports there. Otherwise the command gives the notice. */
    const change = async (
        asked: PublishingChange,
        seen: PublishingState | null,
        refused?: string,
    ) => {
        const why = await write('object.change', { asked, seen }, refused === undefined);
        return why && refused ? say('layers.refused', { why, hint: refused }) : why;
    };
    return { write, change };
}
