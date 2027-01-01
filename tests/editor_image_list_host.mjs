// The real shared host and native worker: the Dependencies image list. Open holds an image file
// whose header reads but whose decoder refuses it, so the document opens refused at each \image
// naming it with that file's problem, as `litryn compile` locates it; a refused file no \image
// names refuses nothing; good bytes at the path clear it. Each image's facts come from the
// engine's readers, and its uses and lowest effective resolution from the current publication,
// which warns (4015) where a placement prints under 150 ppi. argv: litryn, worker.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { EditorWorker } from '../apps/editor/host/worker.mjs';
import { createEditorHost } from '../apps/editor/host/session.mjs';
import { VERSION } from '../apps/editor/host/protocol_constants.mjs';
import { decodeProject } from '../apps/editor/host/project.mjs';
import { portableAssets } from './portable_assets.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';

const [litryn, executable] = process.argv.slice(2).map((p) => path.resolve(p));
const faces = ['Regular', 'Bold', 'Italic', 'BoldItalic'];
const worker = new EditorWorker(executable, [
    'Tinos',
    ...faces.map((f) => path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`)),
]);
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const base64 = (bytes) => Buffer.from(bytes).toString('base64');
const harbour = await fs.readFile('examples/resources/harbour.jpg');
// Cut inside its entropy data: the header reads, the decoder finds the data ends early (3215).
const cut = harbour.subarray(0, Math.floor(harbour.length * 0.6));
const directory = temporaryDirectory('litryn-image-list-');
const source = [
    '\\page(p, width: 6in, height: 6in){',
    '  \\image("images/cut.jpg", x: 0.5in, y: 0.5in, width: 3in)',
    '}',
    '',
].join('\n');
try {
    // `litryn compile` refuses the same file at the same place with the same problem.
    await fs.mkdir(path.join(directory, 'images'));
    await fs.writeFile(path.join(directory, 'images/cut.jpg'), cut);
    await fs.writeFile(path.join(directory, 'cut.litryn'), source);
    const compiled = spawnSync(
        litryn,
        [
            'compile',
            path.join(directory, 'cut.litryn'),
            '--check',
            '--font-dir',
            path.resolve('dependencies/fonts/tinos'),
        ],
        { encoding: 'utf8' },
    );
    assert.notEqual(compiled.status, 0);
    assert.match(compiled.stderr, /cut\.litryn:2:/, compiled.stderr);
    assert.match(compiled.stderr, /ends before its picture does/, compiled.stderr);

    const portable = await portableAssets();
    const host = await createEditorHost({
        worker,
        starter: await fs.readFile('examples/authoring-blank.litryn'),
        manifest: {
            ...portable.manifest,
            workerProtocol: VERSION,
            nativeBuild: JSON.parse(await fs.readFile(executable + '.build.json', 'utf8'))
                .configuration,
        },
        fontIdentities: portable.fontIdentities,
        projectAssets: portable.projectAssets,
    });
    const writer = 'imagelist-writer-aaaaaaaaaaa',
        page = 'imagelist-page-aaaaaaaaaaaaa';
    let current = await host.post('lease', { writer, page });
    const post = (route, extra = {}) =>
        host.post(route, {
            writer,
            page,
            document: current.document,
            revision: current.revision,
            ...extra,
        });
    const nextSequence = () => String(BigInt(current.highWater) + 1n);
    const listing = async () =>
        JSON.parse((await post('library-state', { drawn: true })).dependencies);
    const open = async (text, assets) => {
        current = await post('open', {
            sequence: nextSequence(),
            bytes: base64(Buffer.from(text)),
            name: 'images.litryn',
            assets,
        });
        assert.equal(current.status, 0, 'Open holds the refused file');
        current = await post('render', { sections: true });
    };

    // Opened with the cut file: a problem at its \image, 3215, located where compile says; the
    // image is left out and the rest publishes (LANGUAGE "Problems and their stand-ins").
    await open(source, [{ path: 'images/cut.jpg', bytes: base64(cut) }]);
    assert.equal(current.renderStatus, 0, 'the refused image stands in: the rest publishes');
    const refusal = current.problems.find((p) => p.code === 3215);
    assert(refusal, JSON.stringify(current.problems));
    const line = source.slice(0, refusal.from).split('\n').length;
    assert.equal(line, 2, 'at the \\image naming it');
    let state = await listing();
    const held = state.assets.find((a) => a.path === 'images/cut.jpg');
    assert.equal(held.sha256, sha(cut));
    assert.equal(held.image.format, 'JPEG');
    assert.equal(held.image.problem, 3215);
    assert.deepEqual(held.image.pixels.length, 2);
    assert(held.image.pixels[0] > 0 && held.image.ppi[0] > 0, 'the header still gives its facts');
    assert.equal(held.image.uses, 0, 'the publication places it nowhere: it is left out');

    // Good bytes at the path clear it; the facts and uses follow, and a placement under 150 ppi
    // warns at the \image.
    current = await post('library-supply', { path: 'images/cut.jpg', bytes: base64(harbour) });
    // The path has new bytes at the same source revision. The preceding
    // publication cannot report placements for those bytes.
    const waiting = (await listing()).assets.find((a) => a.path === 'images/cut.jpg');
    assert.equal(waiting.sha256, sha(harbour));
    assert.equal(waiting.image.uses, undefined);
    assert.equal(waiting.image.placedPpi, undefined);
    current = await post('render', { sections: true });
    assert.equal(current.renderStatus, 0, JSON.stringify(current.problems));
    state = await listing();
    const good = state.assets.find((a) => a.path === 'images/cut.jpg').image;
    assert.equal(good.problem, undefined);
    assert.equal(good.uses, 1);
    const expected = Math.floor(good.pixels[0] / 3);
    assert.equal(good.placedPpi, expected, 'its pixels over its 3in');
    assert.equal(good.low, expected < 150);
    assert.equal(
        current.problems.some((p) => p.code === 4015),
        expected < 150,
        'the warning follows the list',
    );

    // Identical bytes leave the publication's dependency evidence intact.
    current = await post('library-supply', { path: 'images/cut.jpg', bytes: base64(harbour) });
    assert.deepEqual((await listing()).assets.find((a) => a.path === 'images/cut.jpg').image, good);

    // The JPEG images example: each placement's resolution along the picture as shown (the turned
    // one's axes swapped by its orientation), and one scaled unevenly; a keystroke and its Undo
    // leave every number as the cold publication gave it.
    {
        const names = ['harbour', 'harbour-grey', 'harbour-cmyk', 'harbour-turned', 'harbour-wide'];
        const example = (await fs.readFile('examples/jpeg-images.litryn', 'utf8')).replace(
            '\\frame(text,',
            '\\group(x: 0in, y: 9in, scale: (x: 100%, y: 300%)){\\image("resources/harbour-grey.jpg", x: 0in, y: 0in, width: 0.5in)}\n \\frame(text,',
        );
        await open(
            example,
            await Promise.all(
                names.map(async (name) => ({
                    path: `resources/${name}.jpg`,
                    bytes: base64(await fs.readFile(`examples/resources/${name}.jpg`)),
                })),
            ),
        );
        assert.equal(current.renderStatus, 0, JSON.stringify(current.problems));
        const placed = async () =>
            Object.fromEntries(
                (await listing()).assets.map((a) => [
                    a.path.slice(10, -4),
                    [a.image.uses, a.image.placedPpi, a.image.orientation],
                ]),
            );
        const cold = await placed();
        assert.deepEqual(cold, {
            harbour: [1, 120, 1],
            // 480 pixels at 2in natural and at 0.5in; 300 pixels over 0.3125in times 3: 320 ppi.
            'harbour-grey': [2, 240, 1],
            'harbour-cmyk': [1, 240, 1],
            'harbour-turned': [1, 240, 6],
            'harbour-wide': [1, 240, 1],
        });
        const warned = current.problems.filter((p) => p.code === 4015).length;
        assert.equal(warned, 1, 'the harbour at 120 ppi');
        const end = Buffer.from(example).length;
        current = await post('command', {
            sequence: nextSequence(),
            kind: 'source',
            changes: [{ from: end, to: end, text: '-- typed\n' }],
        });
        current = await post('render', { sections: true });
        assert.deepEqual(await placed(), cold, 'warm after a keystroke');
        assert.equal(current.problems.filter((p) => p.code === 4015).length, warned);
        current = await post('command', { sequence: nextSequence(), kind: 'undo' });
        current = await post('render', { sections: true });
        assert.deepEqual(await placed(), cold, 'and after its Undo');
        assert.equal(current.problems.filter((p) => p.code === 4015).length, warned);
    }

    // The TIFF images example: each TIFF's facts from the engine's TIFF reader (format, pixels,
    // resolution, colours), its uses and resolution as placed; a TIFF whose data is damaged is
    // held by Open with its problem (3216), its \image refused.
    {
        const names = ['harbour', 'harbour-cmyk16', 'star'];
        const example = await fs.readFile('examples/tiff-images.litryn', 'utf8');
        const tiffs = await Promise.all(
            names.map((name) => fs.readFile(`examples/resources/${name}.tif`)),
        );
        const files = (star) =>
            names.map((name, k) => ({
                path: `resources/${name}.tif`,
                bytes: base64(k === 2 ? star : tiffs[k]),
            }));
        await open(example, files(tiffs[2]));
        assert.equal(current.renderStatus, 0, JSON.stringify(current.problems));
        const facts = Object.fromEntries(
            (await listing()).assets.map((a) => [
                a.path,
                [a.image.format, a.image.pixels, a.image.ppi, a.image.colour, a.image.uses],
            ]),
        );
        assert.deepEqual(facts, {
            'resources/harbour.tif': [
                'TIFF',
                [480, 300],
                [240, 240],
                'RGB, untagged (printed as sRGB)',
                1,
            ],
            'resources/harbour-cmyk16.tif': [
                'TIFF',
                [320, 200],
                [160, 160],
                'CMYK, untagged (printed as sRGB)',
                1,
            ],
            'resources/star.tif': [
                'TIFF',
                [160, 160],
                [160, 160],
                'RGB, untagged (printed as sRGB)',
                1,
            ],
        });
        // Saved as a project: each TIFF an entry named by its digest, `.tif`, its path kept.
        current = await post('command', { sequence: nextSequence(), kind: 'export' });
        const saved = await decodeProject(
            Buffer.from(
                (await post('project-snapshot', { snapshot: current.snapshot })).project,
                'base64',
            ),
        );
        const kept = JSON.parse(saved.entries.get('project.json')).assets;
        assert.deepEqual(
            kept.map((a) => [a.source, a.path.endsWith('.tif')]).sort(),
            names.map((name) => [`resources/${name}.tif`, true]).sort(),
        );
        const damaged = Buffer.from(tiffs[2]);
        for (let k = 16; k < 40; ++k) damaged[k] ^= 0x5a;
        await open(example.replace(sha(tiffs[2]), sha(damaged)), files(damaged));
        const star = (await listing()).assets.find((a) => a.path === 'resources/star.tif');
        assert.equal(star.image.problem, 3216);
        assert(
            current.problems.some((p) => p.code === 3216),
            JSON.stringify(current.problems),
        );
    }

    // A refused file no \image names refuses nothing; it is listed with its problem.
    await open('\\page(p, width: 2in, height: 2in){}\n', [
        { path: 'images/cut.jpg', bytes: base64(cut) },
    ]);
    assert.equal(current.renderStatus, 0, JSON.stringify(current.problems));
    state = await listing();
    const unread = state.assets.find((a) => a.path === 'images/cut.jpg');
    assert.equal(unread.used, false);
    assert.equal(unread.image.problem, 3215);
    assert.equal(unread.image.uses, 0);

    // Bytes that are no image at all still refuse Open, as before.
    const before = current.document;
    const refused = await post('open', {
        sequence: nextSequence(),
        bytes: base64(Buffer.from(source)),
        name: 'images.litryn',
        assets: [{ path: 'images/cut.jpg', bytes: base64(Buffer.alloc(64)) }],
    });
    assert.notEqual(refused.status, 0);
    assert.equal(refused.refusalProblem, 3064);
    assert.equal(host.snapshot().document, before);
    await host.close?.();
    console.log('PASS image list host: held refusals, facts, uses and effective resolution');
} finally {
    await worker.close?.();
    await fs.rm(directory, { recursive: true, force: true });
}
