// Compile-only controls, included by the ordinary editor check. Never imported
// by production. The registry comes from the actual startup, not a key inventory.
import { editorFactories } from '../apps/editor/src/app';
import { startEditor } from '../apps/editor/src/assembly';

startEditor(editorFactories);
const [, ...withoutUi] = editorFactories;
// @ts-expect-error The real UI provider is required for a complete EditorPorts.
startEditor(withoutUi);
const incompatible = [...editorFactories, () => ({ connect: 1 })] as const;
// @ts-expect-error A provider's connect must be callable, not a number.
startEditor(incompatible);
