// The Dependencies panel: each \use a document declares, with its byte identity and whether
// it is writable. A library file's edits have their own scope: Apply replaces the file's exact
// bytes and recomposes dependents; this panel's Undo restores the bytes it last replaced, in
// this tab only. None of it enters the document's source journal or its Undo.
import { $ } from './dom';
import dependenciesCss from './ui/dialogs/dependencies.css?text';
import { adoptSheet } from './ui/kit/adopt_sheet';
import type { EditorPorts } from './editor_ports';
import { loadProblemTexts, problemName } from './core/problem_names';
import { convertibleType, offerCopy, repointChanges } from './image_copies';
import { refusal, say, shown } from './messages/say';
import { base64Encode } from './edits/base64';
import { createFontImport, type FontFacts, fontFactsText } from './ui/dialogs/font_import';
import { browserStorage } from './state/preferences';
import { loadLicences } from './state/embedding_licences';
import { showDocumentLua } from './ui/dialogs/document_lua';
import { withdrawLicence } from './ui/dialogs/embedding_licence';

// The dialog's stylesheet comes with this part, adopted before the dialog opens.
adoptSheet(dependenciesCss);

/** A problem's text by its code. */
const named = (code: number) => problemName({ code });

// An image file's facts, read by the engine (library-state): image_facts, editor_session_library.c.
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
type Asset = {
    path: string;
    sha256: string;
    size: number;
    used: boolean;
    image?: ImageFacts;
    font?: FontFacts;
};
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

const toBase64 = base64Encode;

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

type FallbackUse = { family: string; characters: number; sample: string };

/** Each release fallback family the text needs, with the text it sets (LANGUAGE "Selection"):
 * the release's own, carried by a portable project; listing another family first sets that text
 * in it. */
function fallbackRows(fallback: readonly FallbackUse[]) {
    return fallback.map((used) => {
        const row = document.createElement('article');
        row.className = 'dependency';
        row.dataset.fallback = used.family;
        const heading = document.createElement('h3');
        heading.textContent = `${used.family} — release fallback`;
        const facts = document.createElement('p');
        const more = used.characters > [...used.sample].length ? '…' : '';
        facts.textContent = `Sets ${used.characters} character${used.characters === 1 ? '' : 's'} no family of the text's font-family holds: ${used.sample}${more}. To set them in another family, list it in font-family.`;
        row.append(heading, facts);
        return row;
    });
}

export function createDependencies(
    ports: Pick<
        EditorPorts,
        | 'current'
        | 'pagesCurrent'
        | 'queryLibraries'
        | 'supplyLibrary'
        | 'readLibrary'
        | 'changePublishing'
        | 'replaceDocument'
        | 'view'
        | 'licenseEmbedding'
    >,
): { openDependencies(): void } {
    const dialog = $<HTMLDialogElement>('dependencies-dialog');
    const list = $('dependency-list');
    const notice = $('dependencies-message');
    const editor = $<HTMLFormElement>('dependency-editor');
    const text = $<HTMLTextAreaElement>('dependency-text');
    const picker = $<HTMLInputElement>('dependency-file');
    const undone = new Map<string, Uint8Array[]>();
    let editing = '',
        supplying = '';
    // This tab's Back to book reopens the main file with the included file's current bytes.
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
    // Supply and Replace offer native formats and the formats Place converts to PNG.
    const imagePath = (path: string) =>
        /\.(?:png|jpe?g|tiff?|pdf|svg|webp|gif|bmp|avif)$/i.test(path);
    const imageAccept = '.png,.jpg,.jpeg,.tif,.tiff,.pdf,.svg,.webp,.gif,.bmp,.avif';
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
        await refresh(true);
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
    // Another file of the book in this window, its work unsaved where this file's is: its document,
    // '' where it was refused.
    async function reopen(file: Record<string, unknown>) {
        const { document, untouched } = ports.current!;
        dialog.close();
        const refused = await ports.replaceDocument('open', { ...file, untouched });
        const opened = ports.current?.document ?? document;
        return refused || opened === document ? '' : opened;
    }
    // An included file in its own session, within its book: its own Source, journal and Undo,
    // the book's main file carried read-only at its own name (LANGUAGE §7). A library the
    // document uses opens the same way: the session composes the document with the library's
    // bytes in place (EDITOR_APP "Library sessions").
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
        const { name, source } = current;
        const document = await reopen({
            bytes: chapter,
            name: path.split('/').pop()!,
            libraries: within,
            assets: project.assets,
            // It opens as that file of its book, composing the whole book (LANGUAGE §7).
            book: main,
            bookPath: path,
        });
        if (document) book = { name, source, path, ...project, document };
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
        const document = await reopen({
            bytes: sibling,
            name: path.split('/').pop()!,
            libraries,
            assets: project.assets,
            book: context.main,
            bookPath: path,
        });
        if (document)
            book = {
                name: context.main.split('/').pop()!,
                source: main.bytes,
                path,
                libraries: libraries.filter((file) => file.path !== context.main),
                assets: project.assets,
                document,
            };
    }
    async function backToBook() {
        const kept = book;
        const current = ports.current;
        if (!kept || !current) return;
        // The book's files as this session holds them now: a label renamed here changed the
        // main file and the others with this one (one transaction, LANGUAGE §7).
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
        const opened = await reopen({
            bytes: reopened.source,
            name: reopened.name,
            libraries: [...reopened.libraries, { path: reopened.path, bytes: current.source }],
            assets: reopened.assets,
        });
        if (opened) book = null;
    }
    async function refresh(afterChange = false) {
        // Placements come from the new pages. A refused document still needs its repair controls.
        if (afterChange) await ports.pagesCurrent().catch(() => undefined);
        await loadProblemTexts().catch(() => undefined);
        const state = JSON.parse(await ports.queryLibraries(true)) as {
            trustRequired: boolean;
            ownLibrary?: boolean; // This session's file is a library its document uses.
            // The library's own bytes refused where the document uses it: in this Source.
            ownProblem?: { line: number; column: number; message: string };
            luaFiles?: string[]; // Each file that may hold Lua; '' is this document.
            uses: Use[];
            includes?: {
                path: string;
                status: 'ready' | 'missing' | 'invalid-path' | 'refused';
                book?: boolean; // The book's main file, in one of its files' sessions.
                via?: string; // The file whose \\include names it.
                problem?: { line?: number; column?: number; message: string; chain?: string };
            }[];
            files: string[];
            assets: Asset[];
            // Each file still missing or differing from its pin: what names it stands in.
            unresolved?: { path: string; status: 'missing' | 'pin-differs' }[];
            // The release fallback's families its text needs (LANGUAGE "Selection"): how many
            // characters each sets that no listed family holds, and the first of them.
            release?: { fallback?: FallbackUse[] };
        };
        list.replaceChildren();
        const { includes = [], unresolved = [] } = state;
        if (!state.uses.length && !state.assets.length && !unresolved.length && !includes.length)
            list.textContent = say('dependencies.empty');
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
            said.textContent = state.ownLibrary
                ? `This is the library ${book.path}, opened from ${book.name}, which the preview shows composed with it. Its Source and Undo are the library's own. Back to document opens ${book.name} again with this library's current bytes; this session's Undo history stays here.`
                : `This is ${book.path}, opened from the book ${book.name}. Back to book opens the book again with this file's current bytes; download it first to keep its history.`;
            const button = document.createElement('button');
            button.type = 'button';
            button.textContent = state.ownLibrary ? 'Back to document' : 'Back to book';
            button.addEventListener('click', () => {
                report('');
                backToBook().catch((error) => report(shown(error)));
            });
            row.append(said);
            if (state.ownProblem) {
                const problem = document.createElement('p');
                problem.setAttribute('role', 'alert');
                problem.textContent = `${book.path}:${state.ownProblem.line}:${state.ownProblem.column}: ${state.ownProblem.message}`;
                row.append(problem);
            }
            row.append(button);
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
                included.status === 'ready' && included.book && state.ownLibrary
                    ? 'The document using this library: composed here with it, read-only. Back to document edits it.'
                    : included.status === 'ready' && included.book
                      ? "The book's main file: its settings, names and pages compose with this file here, read-only. Back to book edits it."
                      : included.status === 'ready'
                        ? "Composed in this book: its pages, numbers and references continue here. Its text and records are edited in its own session; this file's own are edited here."
                        : included.status === 'missing'
                          ? 'Missing file: the book composes without it until it is supplied.'
                          : included.status === 'invalid-path'
                            ? 'Invalid path'
                            : 'Refused';
            row.append(heading, said);
            if (included.problem) {
                const problem = document.createElement('p');
                problem.setAttribute('role', 'alert');
                problem.textContent = `${included.problem.line ? `${included.path}:${included.problem.line}:${included.problem.column}: ` : ''}${included.problem.message}${included.problem.chain ? ` (${included.problem.chain})` : ''}`;
                row.append(problem);
            }
            if (state.luaFiles?.includes(included.path))
                said.textContent += ` · ${say('dependencies.contains-lua')}`;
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
                        .catch((error) => report(shown(error)));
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
                        report(shown(error)),
                    );
                });
            } else if (included.status === 'ready') {
                button.textContent = 'Open within the book';
                button.addEventListener('click', () => {
                    report('');
                    openIncluded(included.path, state.files, state.assets).catch((error) =>
                        report(shown(error)),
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
                if (imagePath(path)) picker.accept = imageAccept;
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
            if (facts.problem) problem(`Refused: ${named(facts.problem)}`);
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
                    run().catch((error) => report(shown(error)));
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
                            ? `${asset.path} is refused: ${named(facts.problem!)}. Your browser shows what it can decode; what is missing is filled white. Save copy makes a new high-quality JPEG under images/ and points this document's \\image at it in one Undo step; ${asset.path} stays in the project.`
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
                await ports.supplyLibrary(made.path, toBase64(made.bytes), 'copy');
                const changes = repointChanges(
                    ports.view.state.doc.toString(),
                    asset.path,
                    made,
                    keep,
                );
                if (!changes.length)
                    throw refusal('dependencies.no-image-names', { path: asset.path });
                ports.view.dispatch({ changes, userEvent: 'input.dependencies' });
                report(
                    say('dependencies.copy-saved', {
                        copy: made.path,
                        width: made.width,
                        height: made.height,
                        path: asset.path,
                    }),
                );
                await refresh(true);
            };
            if (facts.problem && facts.format === 'JPEG')
                action('Repair image…', copy('image/jpeg'));
            // A browser decodes a refused PNG or JPEG for its copy; a TIFF it cannot (Chrome and
            // Firefox read none), so a refused TIFF is saved again from its own program.
            if (facts.problem && facts.format !== 'TIFF')
                action('Convert to PNG', copy('image/png'));
            action('Replace from file…', async () => {
                supplying = asset.path;
                picker.accept = imageAccept;
                picker.click();
            });
            list.append(row);
        };
        for (const pinned of unresolved) {
            const held = state.assets.find((asset) => asset.path === pinned.path);
            const missing = pinned.status === 'missing';
            if (!missing && held && /\.(?:png|jpe?g|tiff?|pdf|svg)$/.test(pinned.path)) {
                // A changed file: its sha256 in the source rewritten to the bytes now held.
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
                        if (!changes.length) throw refusal('dependencies.no-pin');
                        ports.view.dispatch({ changes, userEvent: 'input.dependencies' });
                        report(say('dependencies.pin-accepted', { path: pinned.path }));
                        dialog.close();
                    } catch (error) {
                        report(shown(error));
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
            } else if (!includes.some((i) => i.path === pinned.path))
                file(
                    pinned.path,
                    say(missing ? 'dependencies.file-missing' : 'dependencies.file-pin'),
                    true,
                    missing ? 'Supply file…' : 'Replace from file…',
                );
        }
        const licences = loadLicences(browserStorage());
        const listed = (path: string) => unresolved.some((u) => u.path === path);
        for (const asset of state.assets)
            if (asset.image && !listed(asset.path)) imageRow(asset, asset.image);
            else if (!listed(asset.path)) {
                const licensed =
                    asset.font?.embedding === 'restricted' && licences.includes(asset.sha256);
                file(
                    asset.path,
                    `sha256 ${asset.sha256.slice(0, 16)}… (${asset.size} bytes)${asset.used ? '' : ' · Not read by this document'}${asset.font ? fontFactsText(asset.font, licensed) : ''}`,
                    false,
                    'Replace from file…',
                );
                if (licensed)
                    list.lastElementChild?.append(withdrawLicence(ports, asset, refresh, report));
            }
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
                use.lua ? say('dependencies.contains-lua') : '',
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
                    run().catch((error) => report(shown(error)));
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
            // A library opens in its own session from the document's (not from a file of a book).
            if (use.writable && use.sha256 && !ports.current?.book)
                action('Open in Source', async () => {
                    await openIncluded(use.path, state.files, state.assets);
                });
            if (use.writable && use.sha256) {
                action('Edit', async () => {
                    const bytes = await ports.readLibrary(use.path);
                    const content = editableText(bytes);
                    if (content === null) throw refusal('dependencies.not-editable-text');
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
                        report(say('dependencies.library-restored', { path: use.path }));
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
        list.append(...fallbackRows(state.release?.fallback ?? []));
        showDocumentLua($('dependencies-trust'), state, ports.current!.name);
    }
    editor.addEventListener('submit', (event) => {
        event.preventDefault();
        const path = editing;
        supply(path, new TextEncoder().encode(text.value), true)
            .then(() => {
                editor.hidden = true;
                editing = '';
                report(say('dependencies.library-applied', { path }));
            })
            .catch((error) => report(shown(error)));
    });
    $('dependency-cancel').addEventListener('click', () => {
        editor.hidden = true;
        editing = '';
    });
    // Adding faces is their files and one \\font each, in one edit: what a person could write.
    $('dependency-font').append(
        createFontImport({
            supply: (path, bytes) => ports.supplyLibrary(path, toBase64(bytes)),
            declare: async (paths) => {
                const state = ports.current;
                if (!state) throw Error('No document to declare fonts in.');
                await ports.changePublishing(
                    { kind: 'font-add', paths },
                    state.document,
                    state.revision,
                );
                await refresh(true);
                const { assets } = JSON.parse(await ports.queryLibraries()) as { assets: Asset[] };
                return paths
                    .map((face) => face.split('#')[0]) // A collection's face is path#index.
                    .map((path) => ({ path, ...assets.find((a) => a.path === path)?.font }));
            },
            report,
        }),
    );
    $('dependencies-close').addEventListener('click', () => dialog.close());
    // Trust pressed here: what the dialog says follows once the pages made with its Lua are there.
    $<HTMLButtonElement>('dependencies-run').addEventListener('click', () => {
        refresh(true).catch((error) => report(shown(error)));
    });
    picker.addEventListener('change', () => {
        const file = picker.files?.[0];
        const path = supplying;
        picker.value = '';
        picker.accept = '.litryn';
        if (!file || !path) return;
        void (async () => {
            const bytes = new Uint8Array(await file.arrayBuffer());
            const type = imagePath(path) ? convertibleType(bytes) : null;
            if (!type) {
                await supply(path, bytes, true);
                report(say('dependencies.file-supplied', { path, file: file.name }));
                return;
            }
            // A WebP, GIF, BMP or AVIF for an image is offered as a PNG copy first, as Place
            // offers it (the engine reads none of them).
            const kind = type.slice(6).toUpperCase();
            const png = /\.png$/i.test(path);
            const made = await offerCopy({
                title: 'Convert to PNG',
                explanation: `${file.name} is ${kind === 'GIF' ? 'a GIF (its first frame is shown)' : `a ${kind} file`}, which documents do not place. Save copy makes a lossless PNG of what your browser shows${png ? ` and supplies it as ${path}` : `, stored under images/ by its digest, and points every \\image naming ${path} at it in one Undo step`}. The copy does not follow later edits of ${file.name}.`,
                bytes,
                type,
                output: 'image/png',
                offerTrim: false,
            });
            if (!made) return;
            if (png) {
                await supply(path, made.bytes, true);
                report(say('dependencies.file-converted', { path, file: file.name }));
                return;
            }
            await ports.supplyLibrary(made.path, toBase64(made.bytes), 'copy');
            const changes = repointChanges(ports.view.state.doc.toString(), path, made, null);
            if (!changes.length) throw refusal('dependencies.no-image-names', { path });
            ports.view.dispatch({ changes, userEvent: 'input.dependencies' });
            await refresh(true);
            report(say('dependencies.copy-converted', { copy: made.path, file: file.name, path }));
        })().catch((error) => report(shown(error)));
    });
    return {
        openDependencies() {
            report('');
            editor.hidden = true;
            list.replaceChildren(); // A press on what it said before would be lost as it reads.
            dialog.showModal();
            refresh().catch((error) => report(shown(error)));
        },
    };
}
