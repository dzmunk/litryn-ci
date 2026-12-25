// File → New choices: ordinary bundled source files, copied once. A created document
// holds only their bytes and the files their images name; nothing here is consulted again.
// Their names, descriptions and categories are examples/starters/starters.json, which
// `litryn new` lists too; the blank one there is the document Blank document makes. The
// starters' sources, images and previews (apps/editor/starter-previews) are one chunk of their
// own, starter_files.ts, which the gallery loads as it first shows.
import catalogue from '../../../../../examples/starters/starters.json';
import { heldPart, loadPart } from '../../state/code_parts';

export interface Starter {
    id: string;
    name: string;
    filename: string;
    description: string;
    category: string;
    source: string;
    assets?: { path: string; bytes: string }[];
}

/** A starter as the gallery lists it, before its files are read. */
export type StarterEntry = Omit<Starter, 'source' | 'assets'>;

export const starters: StarterEntry[] = catalogue.map((starter) => ({
    ...starter,
    filename: `${starter.name}.litryn`,
}));

/** The project paths of the images `source` shows: `litryn new` copies the same files. */
const imagePaths = (source: string) => [
    ...new Set([...source.matchAll(/\\image\("([^"]+)"/g)].map((match) => match[1]!)),
];

type Files = typeof import('./starter_files');
const files = heldPart(() => loadPart(() => import('./starter_files')));
const read = async (table: keyof Files, key: string): Promise<string> => {
    const file = (await files())[table][key];
    if (file === undefined)
        throw Error(`No starter file is named ${key}: run tools/starter_previews.py`);
    return file;
};

/** The starter with its source and the files its images name, ready to open. */
export async function loadStarter(entry: StarterEntry): Promise<Starter> {
    const source = await read('sources', entry.id);
    const paths = imagePaths(source);
    if (paths.some((path) => !/^images\/[^/]+$/.test(path)))
        throw Error(`${entry.id}: a starter's images are in images/`);
    const assets = await Promise.all(
        paths.map(async (path) => ({
            path,
            bytes: await read('images', path.slice('images/'.length)),
        })),
    );
    return { ...entry, source, ...(assets.length ? { assets } : {}) };
}

/** The first page of the starter, a JPEG, as an object URL (the page allows blob: images). */
export async function previewOf(id: string): Promise<string> {
    const base64 = await read('previews', id);
    const bytes = Uint8Array.from(atob(base64), (char) => char.charCodeAt(0));
    return URL.createObjectURL(new Blob([bytes], { type: 'image/jpeg' }));
}
