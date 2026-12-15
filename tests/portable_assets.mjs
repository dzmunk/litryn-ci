// What an editor host needs for portable projects, as a built app supplies it: the Tinos faces'
// identities, the manifest's `fonts`, `fontLicense`, font catalogue and hyphenation packs and
// catalogue families (`policies`), and a
// reader of those files by name (apps/editor/build.mjs serves them beside the app).
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import path from 'node:path';

const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');

// The release's hyphenation packs as the build lists them (manifest.policies.hyphenation).
export async function hyphenationPacks() {
    const { packs } = JSON.parse(
        await fs.readFile('dependencies/hyphenation/manifest.json', 'utf8'),
    );
    return Promise.all(
        packs
            .sort((a, b) => (a.language < b.language ? -1 : 1))
            .map(async ({ language, pack_file: file, license }) => ({
                language,
                name: path.basename(file),
                sha256: sha(await fs.readFile(path.join('dependencies/hyphenation', file))),
                license,
            })),
    );
}

// The release's word lists as the build lists them (manifest.policies.words).
export async function wordLists() {
    const { packs } = JSON.parse(
        await fs.readFile('dependencies/line-dictionaries/manifest.json', 'utf8'),
    );
    return Promise.all(
        packs.map(async ({ script, license }) => {
            const file = `dependencies/hyphenation/packs/${script}.words`;
            return {
                script,
                name: path.basename(file),
                sha256: sha(await fs.readFile(file)),
                license,
            };
        }),
    );
}

// The release's font catalogue as the build lists it: its faces (manifest.catalogue), each with its
// family, version and served licence, its families (manifest.policies.fonts), and the files the
// build serves for them, read when a project is written.
async function fontCatalogue() {
    const { families } = JSON.parse(await fs.readFile('dependencies/fonts/catalogue.json', 'utf8'));
    const files = new Map();
    const faces = [];
    for (const family of families) {
        const licenseName = `catalogue-${family.directory}-${family.licenceFile.file}`;
        files.set(licenseName, `dependencies/fonts/${family.directory}/${family.licenceFile.file}`);
        const license = { name: licenseName, sha256: family.licenceFile.sha256 };
        for (const face of family.faces) {
            const at = `${family.directory}/${face.file}`;
            files.set('catalogue-' + face.file, 'dependencies/fonts/' + at);
            faces.push({
                path: at,
                name: 'catalogue-' + face.file,
                sha256: face.sha256,
                family: family.family,
                version: family.version,
                license,
            });
        }
    }
    return {
        faces,
        files,
        families: families.map(({ family, kind, version }) => ({ family, kind, version })),
    };
}

// The release's maths face as the build lists it (manifest.mathFont).
async function mathFont(files) {
    const at = 'dependencies/fonts/stix-two-math/';
    files.set('STIXTwoMath-Regular.otf', at + 'STIXTwoMath-Regular.otf');
    files.set('STIXTwoMath-OFL.txt', at + 'OFL.txt');
    return {
        name: 'STIXTwoMath-Regular.otf',
        sha256: sha(await fs.readFile(at + 'STIXTwoMath-Regular.otf')),
        path: 'stix-two-math/STIXTwoMath-Regular.otf',
        family: 'STIX Two Math',
        version: '2.13',
        license: { name: 'STIXTwoMath-OFL.txt', sha256: sha(await fs.readFile(at + 'OFL.txt')) },
    };
}

export async function portableAssets(fontDir = 'dependencies/fonts/tinos') {
    const files = new Map();
    const fonts = [];
    for (const face of ['Regular', 'Bold', 'Italic', 'BoldItalic']) {
        const name = `Tinos-${face}.ttf`,
            bytes = await fs.readFile(path.join(fontDir, name));
        files.set(name, bytes);
        fonts.push({ name, sha256: sha(bytes) });
    }
    const license = await fs.readFile(path.join(fontDir, 'OFL.txt'));
    const catalogue = await fontCatalogue();
    files.set('Tinos-OFL.txt', license);
    const maths = await mathFont(catalogue.files);
    return {
        fontIdentities: fonts.map((font) => ({ ...font })),
        manifest: {
            fonts,
            fontLicense: { name: 'Tinos-OFL.txt', sha256: sha(license) },
            mathFont: maths,
            catalogue: catalogue.faces,
            policies: {
                hyphenation: await hyphenationPacks(),
                words: await wordLists(),
                fonts: catalogue.families,
            },
        },
        projectAssets: async (name) =>
            files.get(name) ??
            (catalogue.files.has(name) ? fs.readFile(catalogue.files.get(name)) : undefined),
    };
}
