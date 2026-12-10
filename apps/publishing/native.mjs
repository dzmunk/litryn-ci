// Optional Node/process adapter; no browser, HTTP listener, UI controllers or
// system-font discovery. The caller supplies matching built assets and fonts.
import fs from 'node:fs/promises';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { EditorWorker } from '../editor/host/worker.mjs';
import { createEditorHost } from '../editor/host/session.mjs';
import { connectPublishing } from './client.mjs';
export { SDK_VERSION, nextCommand } from './client.mjs';
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
// `mathFont`, optional, is the release's maths face (LANGUAGE_12 §7), which the worker adds to a
// document holding maths or Lua; the browser engine embeds the same face, so hosts agree only
// when the caller supplies it.
export async function createNativePublishing({ worker: executable, assets, fonts, mathFont }) {
    if (!Array.isArray(fonts) || fonts.length !== 4 || fonts.some((f) => typeof f !== 'string'))
        throw Error('Four explicit font files required');
    if (mathFont !== undefined && typeof mathFont !== 'string')
        throw Error('The maths face must be a font file');
    executable = path.resolve(executable);
    assets = path.resolve(assets);
    fonts = fonts.map((file) => path.resolve(file));
    const manifest = JSON.parse(await fs.readFile(path.join(assets, 'manifest.json'), 'utf8'));
    if (
        manifest.version !== 8 ||
        manifest.execution !== 'native' ||
        sha(await fs.readFile(executable)) !== manifest.workerSha256
    )
        throw Error('Native publishing worker/asset mismatch');
    const projectBytes = await fs.readFile(path.join(assets, 'project-assets.json'));
    if (
        projectBytes.byteLength > 4 * 1048576 ||
        sha(projectBytes) !== manifest.files['project-assets.json']
    )
        throw Error('Project asset mismatch');
    const fontIdentities = await Promise.all(
        fonts.map(async (file) => ({
            name: path.basename(file),
            sha256: sha(await fs.readFile(file)),
        })),
    );
    const worker = new EditorWorker(path.resolve(executable), [
        '--evaluate',
        'Tinos',
        ...fonts.map((f) => path.resolve(f)),
        ...(mathFont === undefined ? [] : [path.resolve(mathFont)]),
    ]);
    try {
        const host = await createEditorHost({
            worker,
            starter: Buffer.from('\\paginate(text){Litryn.}\n'),
            manifest,
            fontIdentities,
            projectAssets: JSON.parse(projectBytes),
        });
        return await connectPublishing({
            state: async () => host.snapshot(),
            post: (route, body) => host.post(route, body),
            close: () => worker.close(),
        });
    } catch (error) {
        worker.close();
        throw error;
    }
}
