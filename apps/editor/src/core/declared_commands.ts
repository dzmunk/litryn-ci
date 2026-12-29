// A problem may appear before the publishing graph that says which commands its document and
// libraries declare. The list and the open offer then draw once more with those names.
import { modelKey, sameModel } from './model_key';
import type { EditorPorts } from '../editor_ports';
import type { DeclaredCommand } from '../protocol';
import type { ModelKey } from '../state/slices';
import { onChange } from '../state/store';

export function declaredCommands(
    ports: Pick<EditorPorts, 'current' | 'store'>,
): (redraw: () => void) => readonly DeclaredCommand[] {
    const waiting = new Map<() => void, ModelKey>();
    const names = (key: ModelKey) => {
        const read = ports.store.get().model.publishing;
        return read && sameModel(read.key, key) ? read.graph.commands : null;
    };
    onChange(
        ports.store,
        (s) => s.model.publishing,
        () => {
            const key = modelKey(ports.current);
            const commands = key && names(key);
            for (const [draw, requested] of [...waiting]) {
                const current = key && sameModel(requested, key);
                if (current && !commands) continue;
                waiting.delete(draw);
                if (current && commands?.length) draw();
            }
        },
    );
    return (redraw) => {
        const key = modelKey(ports.current);
        if (!key) return [];
        const commands = names(key);
        if (!commands) waiting.set(redraw, key);
        return commands ?? [];
    };
}
