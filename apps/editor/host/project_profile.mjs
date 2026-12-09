// One closed portable profile for the currently qualified static Tinos family.
// It reports four identities; a platform or runtime hash is none of them.
import { Buffer } from 'buffer';
import { projectDigest } from './project.mjs';
import { IDENTITY } from './protocol_constants.mjs';

const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const hash = (value) => typeof value === 'string' && /^[0-9a-f]{64}$/.test(value);
const json = (value) => Buffer.from(JSON.stringify(value, null, 2) + '\n');
export async function projectProfile(manifest, fontIdentities, family, assets) {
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
        !assets ||
        assets.version !== 1 ||
        !Array.isArray(assets.fonts) ||
        assets.fonts.length !== 4 ||
        !Array.isArray(fontIdentities) ||
        fontIdentities.length !== 4 ||
        family !== 'Tinos'
    )
        throw Error(
            'Portable project requires the pinned Tinos family. Exact source saving remains available.',
        );
    const fonts = [];
    for (let i = 0; i < 4; i++) {
        const declared = assets.fonts[i],
            current = fontIdentities[i];
        if (
            declared.name !== `Tinos-${faces[i]}.ttf` ||
            !hash(declared.sha256) ||
            current.sha256 !== declared.sha256 ||
            typeof declared.bytes !== 'string'
        )
            throw Error('Portable project font mismatch: ' + faces[i]);
        const bytes = Buffer.from(declared.bytes, 'base64');
        if (
            !bytes.length ||
            bytes.toString('base64') !== declared.bytes ||
            (await projectDigest(bytes)) !== declared.sha256
        )
            throw Error('Portable font bytes mismatch: ' + faces[i]);
        fonts.push(bytes);
    }
    if (typeof assets.license?.bytes !== 'string' || !hash(assets.license.sha256))
        throw Error('Portable font license unavailable');
    const license = Buffer.from(assets.license.bytes, 'base64');
    if (
        !license.length ||
        license.toString('base64') !== assets.license.bytes ||
        (await projectDigest(license)) !== assets.license.sha256
    )
        throw Error('Portable font license mismatch');
    const hyphenation = manifest.policies?.hyphenation;
    if (
        !Array.isArray(hyphenation) ||
        hyphenation.length !== 2 ||
        !['en-us', 'da'].every(
            (language, i) =>
                hyphenation[i]?.language === language && hash(hyphenation[i].generatedSha256),
        )
    )
        throw Error('Portable hyphenation identities unavailable');
    // Four separate identities (ROADMAP D8): a difference in any of the last three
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
                flowBody: { measure: '324pt', extent: '540pt' },
                composition: {
                    objective: 'fit-first',
                    scoring: {
                        linePenalty: 10,
                        autoHyphenPenalty: 0,
                    },
                    alignment: 'start',
                    hyphenation: false,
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
            hyphenation: hyphenation.map((h) => ({
                language: h.language,
                sha256: h.generatedSha256,
            })),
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
    return { profile, fonts, licenses: [license] };
}
