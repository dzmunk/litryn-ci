// The Dependencies panel: each \use a document declares, with its byte identity and whether
// it is writable. A library file's edits have their own scope: Apply replaces the file's exact
// bytes and recomposes dependents; this panel's Undo restores the bytes it last replaced, in
// this tab only. None of it enters the document's source journal or its Undo.
import { $ } from './dom';
import type { EditorPorts } from './editor_ports';
import { offerCopy, repointChanges } from './image_repair';

// An image file's facts, read by the engine (library-state): see image_facts in editor_session.c.
type ImageFacts = {
    format: 'PNG' | 'JPEG' | 'TIFF' | 'PDF' | 'SVG';
    pixels?: [number, number]; // As shown: EXIF's orientation applied.
    ppi?: [number, number]; // Its natural resolution.
    colour?: string;
    orientation?: number;
    profileBytes?: number;
    blackK100?: boolean; // A placed SVG's exact black prints as K100 (a CMYK profile is declared).
    problem?: number; // Held refused, with this problem, at each \image naming it.
    uses?: number; // Placements in the current publication; absent when it is not current.
    placedPpi?: number; // Its lowest effective resolution as placed on a printing page.
    low?: boolean; // Under the low-resolution warning's 150 ppi.
};
type Asset = { path: string; sha256: string; size: number; used: boolean; image?: ImageFacts };

type Use = {
    library: string;
    path: string;
    status: 'ready' | 'invalid-path' | 'missing' | 'pin-differs' | 'refused';
    writable: boolean;
    sha256?: string;
    size?: number;
    lua?: boolean;
    commands?: number;
    styles?: string[];
    problem?: { line: number; column: number; message: string };
};

const statusText: Record<Use['status'], string> = {
    ready: 'Ready',
    'invalid-path': 'Invalid path',
    missing: 'Missing file',
    'pin-differs': 'Bytes differ from the sha256 pinned in \\use',
    refused: 'Refused',
};

const toBase64 = (bytes: Uint8Array) => {
    let binary = '';
    for (const byte of bytes) binary += String.fromCharCode(byte);
    return btoa(binary);
};

// The text box cannot represent every byte. Refuse rather than rewrite: a file with CR, NUL, a
// BOM or malformed UTF-8 keeps its exact bytes and is edited elsewhere, then supplied.
const editableText = (bytes: Uint8Array) => {
    if (bytes.includes(13) || bytes.includes(0) || (bytes[0] === 0xef && bytes[1] === 0xbb))
        return null;
    try {
        return new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(bytes);
    } catch {
        return null;
    }
};

export function createDependencies(
    ports: Pick<
        EditorPorts,
        | 'current'
        | 'queryLibraries'
        | 'supplyLibrary'
        | 'readLibrary'
        | 'changePublishing'
        | 'replaceDocument'
        | 'view'
        | 'problemNames'
    >,
): Pick<EditorPorts, 'openDependencies'> {
    const dialog = $<HTMLDialogElement>('dependencies-dialog');
    const list = $('dependency-list');
    const notice = $('dependencies-message');
    const editor = $<HTMLFormElement>('dependency-editor');
    const text = $<HTMLTextAreaElement>('dependency-text');
    const picker = $<HTMLInputElement>('dependency-file');
    const undone = new Map<string, Uint8Array[]>();
    let editing = '';
    let supplying = '';
    // A book's main file, kept while one of its included files is open in its own session, so
    // Back to book can open it again with that file's current bytes. In this tab only.
    let book: {
        name: string;
        source: string;
        path: string;
        libraries: { path: string; bytes: string }[];
        assets: { path: string; bytes: string }[];
        document: string; // The included file's session.
    } | null = null;

    const report = (message: string) => {
        notice.textContent = message;
    };
    const supply = async (path: string, bytes: Uint8Array, undoable: boolean) => {
        if (undoable) {
            const previous = await ports.readLibrary(path).catch(() => null);
            if (previous) {
                const stack = undone.get(path) ?? [];
                stack.push(previous);
                if (stack.length > 16) stack.shift();
                undone.set(path, stack);
            }
        }
        await ports.supplyLibrary(path, toBase64(bytes));
        await refresh();
    };
    // Each file the project holds, as Open with files takes them.
    async function projectFiles(files: string[], assets: { path: string }[], skip: string) {
        const read = async (path: string) => ({
            path,
            bytes: toBase64(await ports.readLibrary(path)),
        });
        const libraries = [];
        for (const path of files) if (path !== skip) libraries.push(await read(path));
        const located = [];
        for (const asset of assets) located.push(await read(asset.path));
        return { libraries, assets: located };
    }
    // An included file in its own session, within its book: its own Source, journal and Undo,
    // the book's main file carried read-only at its own name (LANGUAGE_12 §7).
    async function openIncluded(path: string, files: string[], assets: { path: string }[]) {
        const current = ports.current;
        if (!current) return;
        const chapter = toBase64(await ports.readLibrary(path));
        const project = await projectFiles(files, assets, path);
        // The main file's project path: its name when that is one, else main.litryn.
        const main =
            /^[A-Za-z0-9._-]+\.litryn$/.test(current.name) && current.name !== path
                ? current.name
                : 'main.litryn';
        const within = files.includes(main)
            ? project.libraries
            : [...project.libraries, { path: main, bytes: current.source }];
        const kept = {
            name: current.name,
            source: current.source,
            path,
            libraries: project.libraries,
            assets: project.assets,
            document: '',
        };
        dialog.close();
        const refused = await ports.replaceDocument('open', {
            bytes: chapter,
            name: path.split('/').pop()!,
            libraries: within,
            assets: project.assets,
            // It opens as that file of its book, composing the whole book (LANGUAGE_12 §7).
            book: main,
            bookPath: path,
        });
        if (!refused && ports.current && ports.current.document !== current.document) {
            book = { ...kept, document: ports.current.document };
        }
    }
    // Another file of the same book, from a file's own session within it: the sibling opens
    // within the book, this file's current bytes carried as one of the book's files (its Undo is
    // not, as at any Open), so Back to book from there carries both files' bytes.
    async function openSibling(
        path: string,
        context: { main: string; path: string },
        files: string[],
        assets: { path: string }[],
    ) {
        const current = ports.current;
        if (!current) return;
        const sibling = toBase64(await ports.readLibrary(path));
        const project = await projectFiles(files, assets, path);
        const libraries = [...project.libraries, { path: context.path, bytes: current.source }];
        const main = project.libraries.find((file) => file.path === context.main);
        if (!main) return;
        dialog.close();
        const refused = await ports.replaceDocument('open', {
            bytes: sibling,
            name: path.split('/').pop()!,
            libraries,
            assets: project.assets,
            book: context.main,
            bookPath: path,
        });
        if (!refused && ports.current && ports.current.document !== current.document) {
            book = {
                name: context.main.split('/').pop()!,
                source: main.bytes,
                path,
                libraries: libraries.filter((file) => file.path !== context.main),
                assets: project.assets,
                document: ports.current.document,
            };
        }
    }
    async function backToBook() {
        const kept = book;
        const current = ports.current;
        if (!kept || !current) return;
        // The book's files as this session holds them now: a label renamed here changed the
        // main file and the others with this one (one transaction, LANGUAGE_12 §7).
        const context = current.book;
        let reopened = kept;
        if (context) {
            const state = JSON.parse(await ports.queryLibraries()) as {
                files: string[];
                assets: { path: string }[];
            };
            const project = await projectFiles(state.files, state.assets, context.main);
            reopened = {
                ...kept,
                source: toBase64(await ports.readLibrary(context.main)),
                libraries: project.libraries.filter((file) => file.path !== kept.path),
                assets: project.assets,
            };
        }
        dialog.close();
        const refused = await ports.replaceDocument('open', {
            bytes: reopened.source,
            name: reopened.name,
            libraries: [...reopened.libraries, { path: reopened.path, bytes: current.source }],
            assets: reopened.assets,
        });
        if (!refused && ports.current?.document !== current.document) book = null;
    }
    async function refresh() {
        const state = JSON.parse(await ports.queryLibraries()) as {
            trustRequired: boolean;
            luaFiles?: string[]; // Each file that may hold Lua; '' is this document.
            uses: Use[];
            includes?: {
                path: string;
                status: 'ready' | 'missing' | 'invalid-path' | 'refused';
                book?: boolean; // The book's main file, in one of its files' sessions.
                via?: string; // The file whose \\include names it.
                problem?: { line: number; column: number; message: string; chain?: string };
            }[];
            files: string[];
            assets: Asset[];
            unresolved?: { path: string; status: 'missing' | 'pin-differs' };
        };
        list.replaceChildren();
        const includes = state.includes ?? [];
        if (!state.uses.length && !state.assets.length && !state.unresolved && !includes.length)
            list.textContent = 'This document declares no \\use, and locates no project file.';
        if (book && book.document !== ports.current?.document) book = null;
        // After a reload or a recovery this tab no longer holds the book it came from: the session
        // names it (its main file one of the session's files), so Back to book still opens it.
        const context = ports.current?.book;
        if (!book && context && includes.some((i) => i.book && i.path === context.main)) {
            const project = await projectFiles(state.files, state.assets, context.main);
            book = {
                name: context.main.split('/').pop()!,
                source: toBase64(await ports.readLibrary(context.main)),
                path: context.path,
                libraries: project.libraries,
                assets: project.assets,
                document: ports.current!.document,
            };
        }
        if (book) {
            const row = document.createElement('article');
            row.className = 'dependency';
            row.dataset.book = book.name;
            const said = document.createElement('p');
            said.textContent = `This is ${book.path}, opened from the book ${book.name}. Back to book opens the book again with this file's current bytes; download it first to keep its history.`;
            const button = document.createElement('button');
            button.type = 'button';
            button.textContent = 'Back to book';
            button.addEventListener('click', () => {
                report('');
                backToBook().catch((error) => report(String(error)));
            });
            row.append(said, button);
            list.append(row);
        }
        // The files of this document's book: shown in its pages, edited each in its own session,
        // opened from the main file's session (in a file's own session, its book is read-only).
        const within = includes.some((included) => included.book);
        for (const included of includes) {
            const row = document.createElement('article');
            row.className = 'dependency';
            row.dataset.included = included.path;
            const heading = document.createElement('h3');
            heading.textContent = included.book
                ? `Book — ${included.path}`
                : `Included — ${included.path}${included.via ? ` (by ${included.via})` : ''}`;
            const said = document.createElement('p');
            said.textContent =
                included.status === 'ready' && included.book
                    ? "The book's main file: its settings, names and pages compose with this file here, read-only. Back to book edits it."
                    : included.status === 'ready'
                      ? "Composed in this book: its pages, numbers and references continue here. Its text and records are edited in its own session; this file's own are edited here."
                      : included.status === 'missing'
                        ? 'Missing file: nothing composes until it is supplied.'
                        : included.status === 'invalid-path'
                          ? 'Invalid path'
                          : 'Refused';
            row.append(heading, said);
            if (included.problem) {
                const problem = document.createElement('p');
                problem.setAttribute('role', 'alert');
                problem.textContent = `${included.path}:${included.problem.line}:${included.problem.column}: ${included.problem.message}${included.problem.chain ? ` (${included.problem.chain})` : ''}`;
                row.append(problem);
            }
            // A rename in a book changes its other files with this one: each is downloaded here
            // (Save project keeps them all), after the row's own action.
            const download = () => {
                if (included.status !== 'ready') return;
                const button = document.createElement('button');
                button.type = 'button';
                button.textContent = 'Download';
                button.addEventListener('click', () => {
                    report('');
                    ports
                        .readLibrary(included.path)
                        .then((bytes) => {
                            const url = URL.createObjectURL(new Blob([bytes as BlobPart]));
                            const link = document.createElement('a');
                            link.href = url;
                            link.download = included.path.split('/').pop()!;
                            link.click();
                            URL.revokeObjectURL(url);
                        })
                        .catch((error) => report(String(error)));
                });
                row.append(button);
            };
            const button = document.createElement('button');
            button.type = 'button';
            const context = ports.current?.book;
            if (included.status === 'ready' && within && (included.book || !context)) {
                download();
                list.append(row);
                continue;
            }
            if (included.status === 'ready' && within && context) {
                button.textContent = 'Open within the book';
                button.addEventListener('click', () => {
                    report('');
                    openSibling(included.path, context, state.files, state.assets).catch((error) =>
                        report(String(error)),
                    );
                });
            } else if (included.status === 'ready') {
                button.textContent = 'Open within the book';
                button.addEventListener('click', () => {
                    report('');
                    openIncluded(included.path, state.files, state.assets).catch((error) =>
                        report(String(error)),
                    );
                });
            } else {
                button.textContent = 'Supply file…';
                button.addEventListener('click', () => {
                    report('');
                    supplying = included.path;
                    picker.click();
                });
            }
            row.append(button);
            download();
            list.append(row);
        }
        // The files images and \\font declarations locate. Bytes identify a file; the path finds it.
        const file = (path: string, facts: string, alert: boolean, supplyLabel: string) => {
            const row = document.createElement('article');
            row.className = 'dependency';
            row.dataset.projectFile = path;
            const heading = document.createElement('h3');
            heading.textContent = path;
            const said = document.createElement('p');
            if (alert) said.setAttribute('role', 'alert');
            said.textContent = facts;
            const button = document.createElement('button');
            button.type = 'button';
            button.textContent = supplyLabel;
            button.addEventListener('click', () => {
                report('');
                supplying = path;
                picker.click();
            });
            row.append(heading, said, button);
            list.append(row);
        };
        // An image file: its facts, its problems and what can be done about them.
        const imageRow = (asset: Asset, facts: ImageFacts) => {
            const row = document.createElement('article');
            row.className = 'dependency';
            row.dataset.projectFile = asset.path;
            row.dataset.image = facts.problem ? 'refused' : facts.low ? 'low' : 'ready';
            const heading = document.createElement('h3');
            heading.textContent = asset.path;
            const said = document.createElement('p');
            const ppi = facts.ppi
                ? facts.ppi[0] === facts.ppi[1]
                    ? `${facts.ppi[0]} ppi`
                    : `${facts.ppi[0]} × ${facts.ppi[1]} ppi`
                : '';
            said.textContent = [
                facts.format,
                facts.pixels ? `${facts.pixels[0]} × ${facts.pixels[1]} pixels` : '',
                ppi ? `natural ${ppi}` : '',
                facts.colour ?? '',
                facts.profileBytes ? `profile ${facts.profileBytes} bytes` : '',
                facts.orientation && facts.orientation !== 1
                    ? `EXIF orientation ${facts.orientation}`
                    : '',
                facts.uses === undefined
                    ? 'Uses: not composed yet'
                    : facts.uses === 0
                      ? asset.used
                          ? 'Not painted'
                          : 'Not read by this document'
                      : `Placed ${facts.uses} time${facts.uses === 1 ? '' : 's'}` +
                        (facts.placedPpi !== undefined
                            ? `, ${facts.placedPpi} ppi as placed (lowest)`
                            : ''),
                `sha256 ${asset.sha256.slice(0, 16)}… (${asset.size} bytes)`,
            ]
                .filter(Boolean)
                .join(' · ');
            row.append(heading, said);
            const problem = (text: string) => {
                const p = document.createElement('p');
                p.setAttribute('role', 'alert');
                p.className = 'dependency-problem';
                p.textContent = text;
                row.append(p);
            };
            if (facts.problem)
                problem(
                    `Refused: ${ports.problemNames[facts.problem] ?? `problem ${facts.problem}`}`,
                );
            if (facts.low)
                problem(
                    `Low resolution: ${facts.placedPpi} pixels per inch as placed, under 150; it may print soft. Place it smaller, or replace it with a file with more pixels.`,
                );
            if (facts.blackK100) {
                const note = document.createElement('p');
                note.textContent =
                    "Black mapped to K100: with this document's CMYK profile, its exact black (#000) prints in black ink alone.";
                row.append(note);
            }
            const action = (label: string, run: () => Promise<void>) => {
                const button = document.createElement('button');
                button.type = 'button';
                button.textContent = label;
                button.addEventListener('click', () => {
                    report('');
                    run().catch((error) => report(String(error)));
                });
                row.append(button);
            };
            const copy = (output: 'image/jpeg' | 'image/png') => async () => {
                const original = await ports.readLibrary(asset.path);
                const cmyk = facts.colour?.startsWith('CMYK');
                const made = await offerCopy({
                    title: output === 'image/jpeg' ? 'Repair image' : 'Convert to PNG',
                    explanation:
                        (output === 'image/jpeg'
                            ? `${asset.path} is refused: ${ports.problemNames[facts.problem!] ?? `problem ${facts.problem}`}. Your browser shows what it can decode; what is missing is filled white. Save copy makes a new high-quality JPEG under images/ and points this document's \\image at it in one Undo step; ${asset.path} stays in the project.`
                            : `Save copy makes a lossless PNG of this picture under images/ and points this document's \\image at it in one Undo step; ${asset.path} stays in the project. The copy does not follow later edits of the original.`) +
                        (cmyk ? ' This file is CMYK: the copy is RGB.' : ''),
                    bytes: original,
                    type: facts.format === 'JPEG' ? 'image/jpeg' : 'image/png',
                    output,
                    offerTrim: facts.problem === 3215,
                });
                if (!made) return;
                // The placed width kept where the source writes no size: the original's natural
                // width in points, unless the copy's own is the same.
                const natural =
                    facts.pixels && facts.ppi ? (facts.pixels[0] * 72) / facts.ppi[0] : null;
                const own = (made.width * 72) / made.ppi;
                const keep = natural !== null && Math.abs(natural - own) > 1e-9 ? natural : null;
                await ports.supplyLibrary(made.path, toBase64(made.bytes));
                const changes = repointChanges(
                    ports.view.state.doc.toString(),
                    asset.path,
                    made,
                    keep,
                );
                if (!changes.length) throw Error(`No \\image names ${asset.path}.`);
                ports.view.dispatch({ changes, userEvent: 'input.dependencies' });
                report(
                    `Saved ${made.path} (${made.width} × ${made.height} pixels); every \\image naming ${asset.path} now names it. Undo points them back.`,
                );
                await refresh();
            };
            if (facts.problem && facts.format === 'JPEG')
                action('Repair image…', copy('image/jpeg'));
            // A browser decodes a refused PNG or JPEG for its copy; a TIFF it cannot (Chrome and
            // Firefox read none), so a refused TIFF is saved again from its own program.
            if (facts.problem && facts.format !== 'TIFF')
                action('Convert to PNG', copy('image/png'));
            action('Replace from file…', async () => {
                supplying = asset.path;
                picker.accept = '.png,.jpg,.jpeg,.tif,.tiff,.pdf,.svg';
                picker.click();
            });
            list.append(row);
        };
        const pinned = state.unresolved;
        if (
            pinned?.status === 'pin-differs' &&
            /\.(?:png|jpe?g|tiff?|pdf|svg)$/.test(pinned.path) &&
            state.assets.some((asset) => asset.path === pinned.path)
        ) {
            // A changed file: its sha256 in the source rewritten to the bytes now held.
            const held = state.assets.find((asset) => asset.path === pinned.path)!;
            const row = document.createElement('article');
            row.className = 'dependency';
            row.dataset.projectFile = pinned.path;
            row.dataset.image = 'changed';
            const heading = document.createElement('h3');
            heading.textContent = pinned.path;
            const said = document.createElement('p');
            said.setAttribute('role', 'alert');
            said.textContent =
                'Changed on disk: these bytes differ from the sha256 written in the source. Accept the changed file to point the source at them, or replace it with the bytes the source names.';
            const accept = document.createElement('button');
            accept.type = 'button';
            accept.textContent = 'Accept the changed file';
            accept.addEventListener('click', () => {
                report('');
                try {
                    const source = ports.view.state.doc.toString();
                    const changes = repointChanges(
                        source,
                        pinned.path,
                        { path: pinned.path, digest: held.sha256 },
                        null,
                    ).filter((change) => change.to - change.from === 64);
                    if (!changes.length) throw Error('No \\image names this file with a sha256.');
                    ports.view.dispatch({ changes, userEvent: 'input.dependencies' });
                    report(
                        `The source now pins ${pinned.path} to the bytes held. Undo restores the old sha256.`,
                    );
                    dialog.close();
                } catch (error) {
                    report(String(error));
                }
            });
            const replace = document.createElement('button');
            replace.type = 'button';
            replace.textContent = 'Replace from file…';
            replace.addEventListener('click', () => {
                report('');
                supplying = pinned.path;
                picker.click();
            });
            row.append(heading, said, accept, replace);
            list.append(row);
        } else if (state.unresolved && !includes.some((i) => i.path === state.unresolved?.path))
            file(
                state.unresolved.path,
                state.unresolved.status === 'missing'
                    ? 'Missing file: a declaration locates it here, and nothing composes until it is supplied.'
                    : 'Bytes differ from the sha256 pinned in the declaration.',
                true,
                state.unresolved.status === 'missing' ? 'Supply file…' : 'Replace from file…',
            );
        for (const asset of state.assets)
            if (asset.image && asset.path !== state.unresolved?.path) imageRow(asset, asset.image);
            else if (asset.path !== state.unresolved?.path)
                file(
                    asset.path,
                    `sha256 ${asset.sha256.slice(0, 16)}… (${asset.size} bytes)${asset.used ? '' : ' · Not read by this document'}`,
                    false,
                    'Replace from file…',
                );
        for (const use of state.uses) {
            const row = document.createElement('article');
            row.className = 'dependency';
            const heading = document.createElement('h3');
            heading.textContent = `${use.library} — ${use.path}`;
            const facts = document.createElement('p');
            facts.textContent = [
                statusText[use.status],
                use.writable ? 'Writable project source' : 'Immutable: pinned by sha256 in \\use',
                use.sha256 ? `sha256 ${use.sha256.slice(0, 16)}… (${use.size} bytes)` : '',
                use.styles?.length ? `Styles: ${use.styles.join(', ')}` : '',
                use.commands ? `${use.commands} declared command(s)` : '',
                use.lua ? 'Contains Lua: runs only after you trust this document' : '',
            ]
                .filter(Boolean)
                .join(' · ');
            row.append(heading, facts);
            if (use.problem) {
                const problem = document.createElement('p');
                problem.setAttribute('role', 'alert');
                problem.textContent = `${use.path}:${use.problem.line}:${use.problem.column}: ${use.problem.message}`;
                row.append(problem);
            }
            const action = (label: string, run: () => Promise<void>) => {
                const button = document.createElement('button');
                button.type = 'button';
                button.textContent = label;
                button.addEventListener('click', () => {
                    report('');
                    run().catch((error) => report(String(error)));
                });
                row.append(button);
            };
            if (use.status !== 'invalid-path') {
                action(
                    use.status === 'missing' ? 'Supply file…' : 'Replace from file…',
                    async () => {
                        supplying = use.path;
                        picker.click();
                    },
                );
            }
            if (use.writable && use.sha256) {
                action('Edit', async () => {
                    const bytes = await ports.readLibrary(use.path);
                    const content = editableText(bytes);
                    if (content === null)
                        throw Error(
                            'This file has CR, NUL, a BOM or malformed UTF-8, which the text box cannot keep exactly. Edit it elsewhere and supply it.',
                        );
                    editing = use.path;
                    $('dependency-editing').textContent = `Editing ${use.path}`;
                    text.value = content;
                    editor.hidden = false;
                    text.focus();
                });
                if (undone.get(use.path)?.length)
                    action('Undo library change', async () => {
                        const previous = undone.get(use.path)!.pop()!;
                        await supply(use.path, previous, false);
                        report(`Restored the previous bytes of ${use.path}.`);
                    });
            }
            if (use.sha256)
                action('Download', async () => {
                    const url = URL.createObjectURL(
                        new Blob([(await ports.readLibrary(use.path)) as BlobPart]),
                    );
                    const link = document.createElement('a');
                    link.href = url;
                    link.download = use.path.split('/').pop()!;
                    link.click();
                    URL.revokeObjectURL(url);
                });
            list.append(row);
        }
        $('dependencies-trust').hidden = !state.trustRequired;
        // One grant covers the book (LANGUAGE_12 §7): the prompt names each file holding Lua.
        const lua = (state.luaFiles ?? []).map(
            (path) => path || (ports.current?.name ?? 'this file'),
        );
        $('dependencies-trust').textContent = lua.length
            ? `Lua in ${lua.join(', ')}. It runs only after you trust this document: one grant covers it, every file of its book and every library it uses.`
            : 'A used library contains Lua. It runs only after you trust this document.';
    }
    editor.addEventListener('submit', (event) => {
        event.preventDefault();
        const path = editing;
        supply(path, new TextEncoder().encode(text.value), true)
            .then(() => {
                editor.hidden = true;
                editing = '';
                report(`Applied ${path}. Dependents recompose from its new bytes.`);
            })
            .catch((error) => report(String(error)));
    });
    $('dependency-cancel').addEventListener('click', () => {
        editor.hidden = true;
        editing = '';
    });
    // Adding a face is the file and one \\font declaration: the same source a person could write.
    const fontFile = $<HTMLInputElement>('dependency-font-file');
    const fontFamily = $<HTMLInputElement>('dependency-font-family');
    const fontFace = $<HTMLSelectElement>('dependency-font-face');
    $('dependency-font-add').addEventListener('click', () => {
        report('');
        fontFile.click();
    });
    fontFile.addEventListener('change', () => {
        const file = fontFile.files?.[0];
        fontFile.value = '';
        const state = ports.current;
        if (!file || !state) return;
        const name = file.name.replace(/[^A-Za-z0-9._-]/g, '-');
        const path = `fonts/${name}`;
        void (async () => {
            const family = fontFamily.value.trim();
            if (!family) throw Error('Name the family this file belongs to first.');
            if (!/\.(?:ttf|otf)$/.test(name)) throw Error('A font file ends in .ttf or .otf.');
            await ports.supplyLibrary(path, toBase64(new Uint8Array(await file.arrayBuffer())));
            await ports.changePublishing(
                { kind: 'font-add', family, face: fontFace.value, path },
                state.document,
                state.revision,
            );
            await refresh();
            report(`Declared ${family} ${fontFace.value} from ${path}.`);
        })().catch((error) => report(String(error)));
    });
    $('dependencies-close').addEventListener('click', () => dialog.close());
    picker.addEventListener('change', () => {
        const file = picker.files?.[0];
        const path = supplying;
        picker.value = '';
        picker.accept = '.litryn';
        if (!file || !path) return;
        void file
            .arrayBuffer()
            .then((buffer) => supply(path, new Uint8Array(buffer), true))
            .then(() => report(`Read ${path} from ${file.name}.`))
            .catch((error) => report(String(error)));
    });
    return {
        openDependencies() {
            report('');
            editor.hidden = true;
            dialog.showModal();
            refresh().catch((error) => report(String(error)));
        },
    };
}
