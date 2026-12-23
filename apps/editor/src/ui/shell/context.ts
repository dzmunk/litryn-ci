// What a connected component is given (docs/EDITOR_APP.md, "Components from the kit"):
// the store to read and watch, the commands to run and present, and the events. A component
// never calls core.
import type { Registry } from '../../commands/registry';
import type { Events } from '../../state/events';
import type { EditorState } from '../../state/slices';
import type { Store } from '../../state/store';

export interface UiContext {
    store: Store<EditorState>;
    commands: Pick<Registry, 'run' | 'present' | 'title' | 'spec'>;
    events: Events;
}

/** Runs a command from a control that has no place to show a refusal: the notice line says it. */
export const runCommand = (ui: UiContext, id: string, arg?: unknown) =>
    ui.commands.run(id, arg, true);
