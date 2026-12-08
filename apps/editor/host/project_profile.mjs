// One closed portable profile for the currently qualified static Tinos family.
// It reports four identities; a platform or runtime hash is none of them.
import { Buffer } from 'buffer';
import { projectDigest } from './project.mjs';
import { IDENTITY } from './protocol_constants.mjs';

const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const hash = (value) => typeof value === 'string' && /^[0-9a-f]{64}$/.test(value);
const json = (value) => Buffer.from(JSON.stringify(value, null, 2) + '\n');
// The faces and license a portable project carries are the build's served files, named with
// their digests in the manifest (`fonts`, `fontLicense`); `read(name)` gives a file's bytes when
// a project is first written, and they are checked then.
export async function projectProfile(manifest, fontIdentities, family, read) {
    if (!hash(manifest.nativeBuild?.layoutInputs))
        throw Error(
            'Portable project unavailable: worker layout identity is missing; rebuild matching assets.',
        );
    const providers = manifest.nativeBuild.providers;
    if (
        providers.harfbuzz !== 'vendored' ||
        providers.harfbuzzEnabled !== 'ON' ||
        providers.liang !== 'ON' ||
        providers.png !== 'ON' ||
        providers.luajit !== 'ON' ||
        !['luajit', 'lua51'].includes(providers.luaProvider)
    )
        throw Error(
            'Portable project requires the pinned editor providers. Exact source saving remains available.',
        );
    if (
        typeof read !== 'function' ||
        !Array.isArray(manifest.fonts) ||
        manifest.fonts.length !== 4 ||
        !Array.isArray(fontIdentities) ||
        fontIdentities.length !== 4 ||
        family !== 'Tinos'
    )
        throw Error(
            'Portable project requires the pinned Tinos family. Exact source saving remains available.',
        );
    for (let i = 0; i < 4; i++) {
        const declared = manifest.fonts[i],
            current = fontIdentities[i];
        if (
            declared?.name !== `Tinos-${faces[i]}.ttf` ||
            !hash(declared.sha256) ||
            current.sha256 !== declared.sha256
        )
            throw Error('Portable project font mismatch: ' + faces[i]);
    }
    if (typeof manifest.fontLicense?.name !== 'string' || !hash(manifest.fontLicense.sha256))
        throw Error('Portable font license unavailable');
    const exact = async ({ name, sha256 }, what) => {
        const bytes = Buffer.from(await read(name));
        if (!bytes.length || (await projectDigest(bytes)) !== sha256)
            throw Error(what + ' mismatch: ' + name);
        return bytes;
    };
    // Read once, when a project is first written; a failed read is tried again the next time.
    let files = null;
    const assets = {
        fonts: manifest.fonts,
        license: manifest.fontLicense,
        files: async () => {
            files ??= Promise.all([
                Promise.all(manifest.fonts.map((font) => exact(font, 'Portable font bytes'))),
                exact(manifest.fontLicense, 'Portable font license'),
            ]).then(([fonts, license]) => ({ fonts, licenses: [license] }));
            try {
                return await files;
            } catch (error) {
                files = null;
                throw error;
            }
        },
    };
    // The release's hyphenation packs, each by its language and digest.
    const hyphenation = manifest.policies?.hyphenation;
    if (
        !Array.isArray(hyphenation) ||
        !hyphenation.length ||
        !hyphenation.every(
            (pack, i) =>
                typeof pack?.language === 'string' &&
                (!i || hyphenation[i - 1].language < pack.language) &&
                hash(pack.sha256),
        )
    )
        throw Error('Portable hyphenation identities unavailable');
    // The release's word lists, each by its script and digest.
    const words = manifest.policies?.words;
    if (
        !Array.isArray(words) ||
        !words.every(
            (list, i) =>
                typeof list?.script === 'string' &&
                (!i || words[i - 1].script < list.script) &&
                hash(list.sha256),
        )
    )
        throw Error('Portable word list identities unavailable');
    // Four separate identities (PUBLISHING_SDK "Project and profile fields"): a difference in any of the last three
    // never refuses the source; only exact proof reproduction needs them all.
    const profile = json({
        format: 'litryn-layout-profile',
        version: 3,
        language: { version: IDENTITY.languageVersion },
        layout: {
            profile: IDENTITY.layoutProfile,
            coordinates: 'signed-Q31.32-inch',
            rounding: 'native-layout-v1',
            defaults: {
                family: 'Tinos',
                fontSize: '12pt',
                language: 'en-US',
                fontStyle: 'normal',
                fontWeight: 'normal',
                minimumStrut: { above: '10pt', below: '3pt', rule: 'max-native-font-metrics' },
                paragraph: { before: '0pt', after: '6pt', headingBefore: '12pt' },
                flowBody: { measure: '171.9mm', extent: '258.9mm' },
                composition: {
                    scoring: {
                        linePenalty: 10,
                        autoHyphenPenalty: 5,
                    },
                    alignment: 'start',
                    hyphenation: true,
                    protrusion: false,
                    wordSpacing: { min: '80%', desired: '100%', max: '133%' },
                    glyphScaling: { min: '100%', desired: '100%', max: '100%' },
                    letterSpacing: { min: '0%', desired: '0%', max: '0%' },
                    overrides: 'source-document-and-story-paragraph-style',
                },
                images: 'png-rgb-rgba-8bit-srgb-or-jpeg-8bit-huffman-grey-rgb-cmyk-or-pdf-1.7-page-or-svg-subset-v4',
                color: 'sRGB-proof',
                orientation: 'encoded-pixels-no-metadata-rotation',
            },
        },
        resources: {
            fonts: assets.fonts.map((font, i) => ({
                role: faces[i],
                sha256: font.sha256,
                face: 0,
                instance: 'static',
            })),
            fontLicense: assets.license.sha256,
            hyphenation: hyphenation.map((h) => ({ language: h.language, sha256: h.sha256 })),
            words: words.map((w) => ({ script: w.script, sha256: w.sha256 })),
            providers: {
                harfbuzz: providers.harfbuzz,
                liang: providers.liang,
                png: providers.png,
            },
            evaluation: {
                language: 'litryn-portable-lua51-v1',
                trust: 'explicit-on-each-open',
                quantities: 'native-exact-rational-v1',
                ambientInputs: 'none',
                scripts: 'exact-source-root-setup-and-registered-commands',
            },
        },
        build: { inputs: manifest.nativeBuild.layoutInputs },
    });
    // The release's faces a document uses (the session's `release` report: catalogue families by
    // name, and whether it holds maths), each with its family's licence once, read and checked
    // when a project is written (PUBLISHING "Source-first project bytes").
    const release = async (uses) => {
        const faces = [
            ...(manifest.catalogue ?? []).filter((face) => uses.catalogue.includes(face.family)),
            ...(uses.maths && manifest.mathFont ? [manifest.mathFont] : []),
        ];
        for (const family of [...uses.catalogue, ...(uses.maths ? ['STIX Two Math'] : [])])
            if (!faces.some((face) => face.family === family))
                throw Error(`The project cannot carry ${family}: this build does not list it.`);
        const carried = [],
            licenses = new Map();
        for (const face of faces) {
            try {
                carried.push({
                    path: face.path,
                    family: face.family,
                    version: face.version,
                    bytes: await exact(face, 'Release face'),
                });
                licenses.set(face.license.name, await exact(face.license, 'Release face licence'));
            } catch {
                throw Error(
                    `The project cannot carry ${face.family}: its file cannot be read now. Try again when online.`,
                );
            }
        }
        return { catalogue: carried, licenses: [...licenses.values()] };
    };
    return { profile, files: assets.files, release };
}
