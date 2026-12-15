// Fonts into the project (LANGUAGE "Fonts"): font files from the file chooser, or a family from
// this computer where the browser lends its fonts (Chromium's local font access). Each face is
// copied into the project's files under fonts/ and declared by one \font as its file describes
// itself, every face in one edit; a collection's file is copied once, and each face it holds (or,
// from this computer, the face chosen) declared with its index.
import { refusal, say, shown } from '../../messages/say';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { selectField } from '../kit/select_field';

/** A font file as it describes itself, its licence's embedding permission, and its instances in
 * use: each [weight, width in thousandths] its declared faces' text is drawn at in the current
 * publication (font_file_facts and font_facts in editor_session_library.c), absent when not
 * current. */
export type FontFacts = { embedding: string; family?: string; instances?: [number, number][] };
const licence: Record<string, string> = {
    preview: ' · Licensed for preview and print: a project carrying it warns',
    restricted: ' · Licence forbids embedding: PDF and SVG export refuse text set in it',
};

/** A font file's line in Dependencies: what its licence limits, then each instance in use. A
 * restricted file the person holds an embedding licence for says so (state/embedding_licences). */
export const fontFactsText = (font: FontFacts, licensed = false) =>
    (font.embedding === 'restricted' && licensed
        ? ' · Restricted — embedding licensed on this computer'
        : (licence[font.embedding] ?? '')) +
    (!font.instances
        ? ''
        : font.instances.length
          ? ' · In use: ' +
            [...font.instances]
                .sort((a, b) => a[0] - b[0] || a[1] - b[1])
                .map(([weight, width]) =>
                    width === 1000 ? `weight ${weight}` : `weight ${weight} at ${width / 10}%`,
                )
                .join(', ')
          : ' · Not drawn in this publication');

/** A face the browser lends (Chromium's FontData). */
type LocalFace = { family: string; postscriptName: string; blob(): Promise<Blob> };
type LocalFonts = { queryLocalFonts?: () => Promise<LocalFace[]> };
type Kind = 'ttf' | 'otf' | 'ttc';
/** What the session reads of a declared file: its licence's permission (LANGUAGE "Fonts"). */
type DeclaredFont = { path: string } & Partial<FontFacts>;

/** A face file's kind from its first bytes: TrueType or CFF outlines, a collection, or neither. */
export function fontKind(bytes: Uint8Array): Kind | null {
    const tag = String.fromCharCode(...bytes.subarray(0, 4));
    if (tag === 'ttcf') return 'ttc';
    if (tag === 'OTTO') return 'otf';
    return tag === '\0\x01\0\0' || tag === 'true' ? 'ttf' : null;
}

const u16 = (b: Uint8Array, at: number) => (b[at] << 8) | b[at + 1];
const u32 = (b: Uint8Array, at: number) => u16(b, at) * 65536 + u16(b, at + 2);

/** How many faces a collection's file holds, from its header. */
export function collectionFaces(bytes: Uint8Array) {
    return bytes.length >= 12 ? u32(bytes, 8) : 0;
}

/** The face of a collection whose PostScript name (name ID 6) is `name`, or -1. */
export function collectionFace(bytes: Uint8Array, name: string) {
    for (let face = 0; face < collectionFaces(bytes); ++face) {
        const at = u32(bytes, 12 + 4 * face);
        for (let t = 0; t < u16(bytes, at + 4); ++t) {
            const record = at + 12 + 16 * t;
            if (String.fromCharCode(...bytes.subarray(record, record + 4)) !== 'name') continue;
            const table = u32(bytes, record + 8),
                strings = table + u16(bytes, table + 4);
            for (let r = 0; r < u16(bytes, table + 2); ++r) {
                const entry = table + 6 + 12 * r;
                if (u16(bytes, entry + 6) !== 6) continue;
                const text = bytes.subarray(
                    strings + u16(bytes, entry + 10),
                    strings + u16(bytes, entry + 10) + u16(bytes, entry + 8),
                );
                const wide = u16(bytes, entry) === 3 || u16(bytes, entry) === 0;
                const spelled = wide
                    ? String.fromCharCode(
                          ...Array.from({ length: text.length >> 1 }, (_, i) => u16(text, 2 * i)),
                      )
                    : String.fromCharCode(...text);
                if (spelled === name) return face;
            }
        }
    }
    return -1;
}

/** The project path a face is copied to: its name as one path segment, its kind's extension. */
export function fontPath(name: string, kind: Kind) {
    const stem = name
        .replace(/\.(?:ttf|otf|ttc|otc)$/i, '')
        .replace(/[^A-Za-z0-9._-]/g, '-')
        .replace(/^[.-]+/, '');
    return `fonts/${stem || 'font'}.${kind}`;
}

/** Each family's faces, the families in name order. */
export function localFamilies(faces: readonly LocalFace[]) {
    const families = new Map<string, LocalFace[]>();
    for (const face of faces)
        families.set(face.family, [...(families.get(face.family) ?? []), face]);
    return new Map([...families].sort(([a], [b]) => a.localeCompare(b)));
}

/** What adding says: the faces declared, and each one's licence that limits it. */
export function addedText(declared: readonly DeclaredFont[]) {
    const files = [...new Map(declared.map((d) => [d.path, d])).values()];
    const limits = files.flatMap(({ path, embedding }) =>
        embedding === 'restricted'
            ? [say('dependencies.font-restricted', { path })]
            : embedding === 'preview'
              ? [say('dependencies.font-preview', { path })]
              : [],
    );
    const families = [...new Set(declared.map((d) => d.family).filter(Boolean))].join(', ');
    const count = declared.length;
    const head =
        count === 1
            ? families
                ? say('dependencies.font-declared-of', { families })
                : say('dependencies.font-declared')
            : families
              ? say('dependencies.fonts-declared-of', { count, families })
              : say('dependencies.fonts-declared', { count });
    return [head, ...limits].join(' ');
}

type FontImportPorts = {
    supply(path: string, bytes: Uint8Array): Promise<void>;
    /** Declares each supplied file in one edit and answers what the session reads of each. */
    declare(paths: string[]): Promise<DeclaredFont[]>;
    report(message: string): void;
};

/** The faces' files supplied, then declared together: nothing is declared if one is refused. A
 * collection's file declares every face it holds, or, lent by this computer, the face named
 * (`face`, its PostScript name), its file named `file`; a face of a collection is its path, `#`
 * and its index. */
async function add(
    ports: FontImportPorts,
    faces: { name: string; bytes: Uint8Array; face?: string; file?: string }[],
) {
    const files = faces.map(({ name, bytes, face, file }) => {
        const kind = fontKind(bytes);
        if (!kind) throw refusal('dependencies.font-unknown', { name });
        const path = fontPath(kind === 'ttc' ? (file ?? name) : name, kind);
        if (kind !== 'ttc') return { path, bytes, declared: [path] };
        const count = collectionFaces(bytes);
        const chosen = face === undefined ? -1 : collectionFace(bytes, face);
        if (face !== undefined && chosen < 0)
            throw refusal('dependencies.font-collection-face', { name });
        const indexes = chosen >= 0 ? [chosen] : Array.from({ length: count }, (_, i) => i);
        return { path, bytes, declared: indexes.map((i) => `${path}#${i}`) };
    });
    const supplied = new Set<string>();
    for (const { path, bytes } of files)
        if (!supplied.has(path)) {
            supplied.add(path);
            await ports.supply(path, bytes);
        }
    ports.report(addedText(await ports.declare([...new Set(files.flatMap((f) => f.declared))])));
}

/** The families this computer lends, and Add family for the one chosen. */
function familyPicker(ports: FontImportPorts, faces: readonly LocalFace[]) {
    const families = localFamilies(faces);
    if (!families.size) throw refusal('dependencies.fonts-lent-none');
    const family = selectField({
        label: 'Family',
        test: 'dependencies.font-local-family',
        choices: [...families.keys()].map((f) => ({ value: f, label: f })),
    });
    // A face lent from a collection arrives as the whole collection: its face is the one with its
    // PostScript name, and the file is named for its family.
    const read = (face: LocalFace) =>
        face.blob().then(async (blob) => ({
            name: face.postscriptName,
            bytes: new Uint8Array(await blob.arrayBuffer()),
            face: face.postscriptName,
            file: face.family,
        }));
    const addFamily = button({
        label: 'Add family',
        variant: 'primary',
        test: 'dependencies.font-local-add',
        onClick: () =>
            void Promise.all((families.get(family.control.value) ?? []).map(read))
                .then((chosen) => add(ports, chosen))
                .catch((error) => failed(ports, error)),
    });
    const row = make('div');
    row.append(family.element, addFamily);
    return row;
}

const failed = (ports: FontImportPorts, error: unknown) => ports.report(shown(error));

/** The file chooser, and, where the browser lends this computer's fonts, a family from them. */
export function createFontImport(ports: FontImportPorts, local: LocalFonts = window as LocalFonts) {
    const root = make('div');
    const chooser = make('input');
    chooser.dataset.test = 'dependencies.font-file';
    chooser.type = 'file';
    chooser.accept = '.ttf,.otf,.ttc,.otc';
    chooser.multiple = true;
    chooser.hidden = true;
    chooser.addEventListener('change', () => {
        const chosen = [...(chooser.files ?? [])];
        chooser.value = '';
        if (!chosen.length) return;
        void Promise.all(
            chosen.map(async (f) => ({
                name: f.name,
                bytes: new Uint8Array(await f.arrayBuffer()),
            })),
        )
            .then((faces) => add(ports, faces))
            .catch((error) => failed(ports, error));
    });
    const files = button({
        label: 'Add font files…',
        test: 'dependencies.font-add',
        onClick: () => {
            ports.report('');
            chooser.click();
        },
    });
    root.append(chooser, files);
    const query = local.queryLocalFonts?.bind(local);
    if (!query) return root;
    // The browser asks the person once; the family list is what it lends.
    let picker: HTMLElement | null = null;
    const fromComputer = button({
        label: 'Add fonts from this computer…',
        test: 'dependencies.font-local',
        onClick: () => {
            ports.report('');
            void query()
                .catch(() => {
                    throw refusal('dependencies.fonts-not-lent');
                })
                .then((faces) => {
                    picker?.remove();
                    picker = familyPicker(ports, faces);
                    root.append(picker);
                })
                .catch((error) => failed(ports, error));
        },
    });
    root.append(fromComputer);
    return root;
}
