// Properties reads the document's composition while nothing is selected. The graph goes first
// in the session's query slot, then the settings. A new reading lets the graph catch up.
import type { EditorPorts } from '../../editor_ports';

type ReadingPorts = Pick<
    EditorPorts,
    'busy' | 'pending' | 'disconnected' | 'sourceComposition' | 'store' | 'readComposition'
>;

export function readDocumentComposition(ports: ReadingPorts, follow: () => void) {
    if (
        ports.busy ||
        ports.pending.length ||
        ports.disconnected ||
        ports.sourceComposition ||
        ports.store.get().selection.subject.kind !== 'nothing'
    )
        return;
    const before = ports.store.get().model.composition;
    void ports.readComposition().then(() => {
        if (ports.store.get().model.composition !== before) follow();
    });
}
