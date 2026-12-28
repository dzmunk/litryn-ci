// Whether a document layer prints (LANGUAGE §4): one checked edit of
// `\document(non-printing: [...])`, one Undo step, at the revision the command runs on.
import { refusal, say } from '../messages/say';
import { sameSources } from '../core/model_key';
import type { Outcome } from '../state/slices';
import { change } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';

/** A document layer, by name, and whether it is left out of output, for the document shown. */
type LayerPrinting = { layer: string; nonPrinting: boolean; document: string };

/** The non-printing layers, by index bottom first, with one layer added or taken away; null when
 * no layer has that name. */
export function printingLayers(
    layers: readonly { name: string; nonPrinting: boolean }[],
    layer: string,
    nonPrinting: boolean,
): number[] | null {
    const at = layers.findIndex((l) => l.name === layer);
    if (at < 0) return null;
    return layers.flatMap((l, k) => ((k === at ? nonPrinting : l.nonPrinting) ? [k] : []));
}

function setLayerPrinting(context: CommandContext, arg: unknown): Promise<Outcome> | Outcome {
    const { layer, nonPrinting, document } = arg as LayerPrinting;
    const { session } = context.services;
    return change(
        context,
        async () => {
            const live = session.current;
            if (live?.document !== document) throw refusal('editor.other-document');
            const read = context.state().model.publishing;
            const layers = read && sameSources(read.key, live) ? read.graph.documentLayers : null;
            const listed = layers && printingLayers(layers, layer, nonPrinting);
            if (!listed) throw refusal('commands.no-layer', { layer });
            await session.changePublishing(
                { kind: 'non-printing', layers: listed },
                live.document,
                live.revision,
            );
        },
        () => say('commands.layer-refused'),
    );
}

export const layerSpecs: readonly CommandSpec[] = [
    {
        id: 'document.set-layer-printing',
        label: 'Set Layer Printing',
        scope: 'application',
        shows: false,
        run: setLayerPrinting,
    },
];
