import { createPublishing } from './publishing';
// Composition only. Each controller owns its state; descriptors connect live
// ports without copying snapshots, queues, or publication lifecycle state.
import { createLocalRecovery } from './local_recovery';
import { createActions } from './actions';
import { createDependencies } from './dependencies';
import { startEditor } from './assembly';
import { createFileOperations } from './file_operations';
import { createPublicationController } from './publication_controller';
import { createSession } from './session';
import { createSourceEditor } from './source_editor';
import { createTransport } from './transport';
import { createUi } from './ui';
import { createVisualInput } from './visual_input';
export const editorFactories = [
    createUi,
    createActions,
    createSourceEditor,
    createPublicationController,
    createVisualInput,
    createFileOperations,
    createDependencies,
    createTransport,
    createSession,
    createLocalRecovery,
    createPublishing,
] as const;
await startEditor(editorFactories);
