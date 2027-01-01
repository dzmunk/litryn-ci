// Open from the file picker: a source file opens as it is; a project opens with its libraries
// and assets once its profile is checked against this build, and its exact source stays
// extractable whatever Open decides (EDITOR_APP "Application and files").
import { base64Encode as base64 } from '../edits/base64';
import { loadPart } from '../state/code_parts';
import { refusal, say, shown } from '../messages/say';
import { bytes, download, replaceDocument, type Files } from './files_document';

/** One read of a chosen file; a later choice or a changed document supersedes it. */
interface Attempt {
    readonly file: File;
    readonly before: { document: string; revision: string } | null;
    current(): boolean;
}

// A project's reader, and the byte coder it brings, load when a project is first opened.
const projectReader = () => loadPart(() => import('../../host/project.mjs'));

/** Opens a project's source with its files, offering its exact source meanwhile. */
async function openProject(
    f: Files,
    attempt: Attempt,
    raw: Uint8Array,
    offer: (extraction: { bytes: Uint8Array; name: string } | null) => void,
) {
    const { deps } = f;
    const { decodeProject, requireProjectProfile } = await projectReader();
    const parsed = await decodeProject(raw).catch((error: unknown) => {
        console.warn(error);
        throw refusal('files.not-a-project');
    });
    if (!attempt.current()) throw refusal('editor.changed-meanwhile');
    const source = parsed.entries.get('source.litryn')!;
    const name = attempt.file.name.slice(0, -8);
    offer({ bytes: source, name });
    const host = deps.session.host();
    if (!host?.projectProfile) {
        console.warn(host?.projectError);
        throw refusal('files.projects-unavailable');
    }
    // A project missing entries it lists is damaged, whichever build wrote it.
    if (parsed.missing.length) {
        console.warn(`Missing project entries: ${parsed.missing.join(', ')}`);
        throw refusal('files.not-a-project');
    }
    // An unsupported source language refuses and exact source extraction remains available;
    // another build's layout or resources are stated.
    let identities: ReturnType<typeof requireProjectProfile>;
    try {
        identities = requireProjectProfile(parsed, bytes(host.projectProfile));
    } catch (error) {
        console.warn(error);
        throw refusal('files.project-other-build');
    }
    await replaceDocument(f, 'open', {
        bytes: base64(source),
        name,
        untouched: 'opened',
        profile: base64(parsed.entries.get('profile.json')!),
        libraries: parsed.libraries.map((library) => ({
            path: library.path,
            bytes: base64(library.bytes!),
        })),
        assets: parsed.assets.map((asset) => ({ path: asset.path, bytes: base64(asset.bytes!) })),
        // The release's faces it carries: this build's own need no fetch.
        catalogue: parsed.catalogue.map((face) => ({
            path: face.path,
            family: face.family,
            version: face.version,
            bytes: base64(face.bytes!),
        })),
    });
    if (deps.session.current()?.document === attempt.before?.document) return;
    offer(null);
    // Nothing on the page says the pages may differ from the project's own: this does.
    const faces = deps.session.current()?.releaseDiffers ?? [];
    if (identities.differs.length || faces.length)
        deps.message(openedText(identities.differs, faces), 'confirmation');
}

/** What opening says of a project made elsewhere: the identities that differ from this build's,
 * and the release faces it carries that this build lacks, whose own faces are used. */
function openedText(differs: readonly string[], faces: readonly string[]) {
    return [
        differs.length
            ? say('files.opened-other-build', { parts: differs.join(', ') })
            : say('files.opened'),
        faces.length === 1
            ? say('files.carried-face-differs', { faces: faces[0]! })
            : faces.length
              ? say('files.carried-faces-differ', { faces: faces.join(', ') })
              : '',
    ]
        .filter(Boolean)
        .join(' ');
}

/** The picker opens the chosen file; Extract Source downloads a refused project's source. */
export function listenOpenFile(f: Files) {
    const { hosts, session } = f.deps;
    let serial = 0;
    let extraction: { bytes: Uint8Array; name: string } | null = null;
    const offer = (next: typeof extraction) => {
        extraction = next;
        hosts.extractSource.hidden = !next;
    };
    hosts.extractSource.addEventListener('click', () => {
        if (extraction) download(extraction.bytes, extraction.name);
    });
    hosts.openFile.addEventListener('change', (event) => {
        const input = event.target as HTMLInputElement,
            file = input.files?.[0];
        input.value = '';
        if (!file) return;
        const id = ++serial,
            before = session.current();
        const attempt: Attempt = {
            file,
            before,
            current: () =>
                id === serial &&
                before?.document === session.current()?.document &&
                before?.revision === session.current()?.revision,
        };
        offer(null);
        void open(f, attempt, offer).catch((error) => {
            if (id === serial && before?.document === session.current()?.document)
                f.deps.message(shown(error));
        });
    });
}

async function open(
    f: Files,
    attempt: Attempt,
    offer: (extraction: { bytes: Uint8Array; name: string } | null) => void,
) {
    const raw = new Uint8Array(await attempt.file.arrayBuffer());
    if (!attempt.current()) throw refusal('editor.changed-meanwhile');
    if (attempt.file.name.endsWith('.litryn-project')) await openProject(f, attempt, raw, offer);
    else
        await replaceDocument(f, 'open', {
            bytes: base64(raw),
            name: attempt.file.name,
            untouched: 'opened',
        });
}
