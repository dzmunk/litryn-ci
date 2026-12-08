// Whether a document layer prints (LANGUAGE §4): one checked edit of
// `\document(non-printing: [...])`, one Undo step, at the revision the command runs on.
import { refusal, say } from '../messages/say';
import type { Outcome } from '../state/slices';
import { change } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';

/** A document layer, by name, and whether it is left out of output, for the document shown. */
type LayerPrinting = { layer: string; nonPrinting: boolean; document: string };

/** The non-printing mask with one layer set or cleared: bit k for layer k, bottom first. */
export function printingMask(
    layers: readonly { name: string; nonPrinting: boolean }[],
    layer: string,
    nonPrinting: boolean,
): number | null {
    const at = layers.findIndex((l) => l.name === layer);
    if (at < 0) return null;
    const mask = layers.reduce((bits, l, k) => bits | (l.nonPrinting ? 1 << k : 0), 0);
    return nonPrinting ? mask | (1 << at) : mask & ~(1 << at);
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
            const layers = read?.key.revision === live.revision ? read.graph.documentLayers : null;
            const value = layers && printingMask(layers, layer, nonPrinting);
            if (value === null || value === undefined)
                throw refusal('commands.no-layer', { layer });
            await session.changePublishing(
                { kind: 'non-printing', value },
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
        run: setLayerPrinting,
    },
];
