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

/** Runs a command from a control; its outcome is in the feedback slice. */
export const runCommand = (ui: UiContext, id: string, arg?: unknown) =>
    void ui.commands.run(id, arg);
