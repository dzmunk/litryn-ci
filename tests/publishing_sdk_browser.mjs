import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { createNativePublishing, nextCommand } from '../apps/publishing/native.mjs';
import { writeProjectEntries, encodeProject } from '../apps/editor/host/project.mjs';
import { launchBrowserEditor } from '../tools/editor_browser.mjs';
import { withEditorBrowser } from './editor_browser_driver.mjs';
import { temporaryDirectory } from './temporary_directory.mjs';
const [worker, assets, browser = 'google-chrome', nativeAssets = process.env.LITRYN_EDITOR_ASSETS] =
    process.argv.slice(2);
const scratch = temporaryDirectory('litryn-sdk-');
const source = Buffer.from(
    '\ufeff\\command(badge){ return doc.text("Generated") }\r\n' +
        (await fs.readFile('examples/publishing-blank.litryn', 'utf8'))
            .replace(
                '\\blankline',
                String.raw`Alpha \strong{bold} \emph{italic} \strong{\emph{both}} \badge`,
            )
            .replaceAll('\n', '\r\n'),
);
const native = await createNativePublishing({
    worker,
    assets: nativeAssets,
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
        path.resolve(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
    ),
    // The browser engine embeds the release's maths face; a document holding Lua takes it.
    mathFont: path.resolve('dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf'),
});
let publication, expected, projection, pdf, svg, editorial;
try {
    let s = await native.snapshot();
    s = await native.openSource(nextCommand(s), source, 'Crosshost.litryn');
    assert.equal(s.result.status, 0);
    projection = s.projection;
    s = await native.mutate(nextCommand(s), { kind: 'trust' });
    s = await native.compose({ document: s.document, revision: s.revision });
    assert.equal(s.layout.state, 'current');
    expected = (
        await native.facts(
            { document: s.document, revision: s.revision },
            s.layout.publication.publication,
        )
    ).bytes;
    pdf = (
        await native.proof(
            { document: s.document, revision: s.revision },
            s.layout.publication.publication,
            { format: 'pdf' },
        )
    ).bytes;
    svg = (
        await native.proof(
            { document: s.document, revision: s.revision },
            s.layout.publication.publication,
            { format: 'svg', page: 0 },
        )
    ).bytes;
    assert(pdf?.length && svg?.length);
    const savedProject = await native.saveProject(nextCommand(s));
    publication = savedProject.bytes;
    s = savedProject.state;
    const editorialSource = await fs.readFile('examples/field-notes.litryn'),
        assets = [
            {
                path: 'resources/river.png',
                bytes: await fs.readFile('examples/resources/river.png'),
            },
        ],
        fonts = await Promise.all(
            ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((f) =>
                fs.readFile(`dependencies/fonts/tinos/Tinos-${f}.ttf`),
            ),
        );
    const project = await encodeProject(
        await writeProjectEntries({
            source: editorialSource,
            assets,
            fonts,
            licenses: [await fs.readFile('dependencies/fonts/tinos/OFL.txt')],
            profile: s.profile,
        }),
    );
    s = await native.openProject(nextCommand(s), project, 'Field Notes.litryn');
    assert.equal(s.result.status, 0);
    assert(!s.trusted);
    s = await native.mutate(nextCommand(s), { kind: 'trust' });
    s = await native.compose({ document: s.document, revision: s.revision });
    assert.equal(s.layout.state, 'current');
    const owner = { document: s.document, revision: s.revision },
        pub = s.layout.publication.publication,
        report = (await native.preflight(owner, pub)).report;
    assert.deepEqual(report, { pages: 4, blocked: 0, flags: Array(18).fill(0) });
    editorial = {
        project,
        source: editorialSource,
        expected: (await native.facts(owner, pub)).bytes,
        pdf: (await native.proof(owner, pub, { format: 'pdf' })).bytes,
        svg: [],
    };
    for (let page = 0; page < 4; page++)
        editorial.svg.push((await native.proof(owner, pub, { format: 'svg', page })).bytes);
    assert(editorial.pdf?.length && editorial.svg.every((v) => v?.length));
    // An independently encoded project of the same source reopens in a fresh session
    // and composes to the same canonical facts and proof.
    const readableSource = await fs.readFile('examples/field-notes.litryn');
    const readableProject = await encodeProject(
        await writeProjectEntries({
            source: readableSource,
            assets,
            fonts,
            licenses: [await fs.readFile('dependencies/fonts/tinos/OFL.txt')],
            profile: s.profile,
        }),
    );
    s = await native.openProject(nextCommand(s), readableProject, 'Field Notes readable.litryn');
    assert.equal(s.result.status, 0);
    assert(!s.trusted);
    s = await native.mutate(nextCommand(s), { kind: 'trust' });
    s = await native.compose({ document: s.document, revision: s.revision });
    assert.equal(s.layout.state, 'current');
    {
        const owner = { document: s.document, revision: s.revision },
            pub = s.layout.publication.publication;
        assert(
            (await native.facts(owner, pub)).bytes.equals(editorial.expected),
            'independent reopen: identical native canonical facts',
        );
        assert(
            (await native.proof(owner, pub, { format: 'pdf' })).bytes.equals(editorial.pdf),
            'independent reopen: identical native PDF',
        );
    }
    editorial.readable = { project: readableProject, source: readableSource };
} finally {
    native.close();
}
const file = path.join(scratch, 'Crosshost.litryn-project');
await fs.writeFile(file, publication);
await fs.writeFile(path.join(scratch, 'native-layout.ltf'), expected);
const digest = createHash('sha256').update(expected).digest('hex'),
    app = await launchBrowserEditor(assets);
try {
    await withEditorBrowser(browser, async (b) => {
        const click = async (id) => {
            await b.wait(() =>
                b.evaluate(
                    `!!document.getElementById(${JSON.stringify(id)})&&!document.getElementById(${JSON.stringify(id)}).disabled`,
                ),
            );
            await b.clickElement('#' + id);
        };
        const settled = () =>
            b.wait(() => b.evaluate(`!document.getElementById('apply').disabled`));
        const noError = async () =>
            assert.equal(await b.evaluate(`document.getElementById('error').textContent`), '');
        let stage = 'startup';
        try {
            await b.viewport(1200, 1000);
            await b.navigate(new URL('publishing.html', app.url).href);
            await settled();
            await noError();
            stage = 'resolved-open';
            await b.files('#open', [file]);
            await b.wait(() =>
                b.evaluate(
                    `document.getElementById('source').value===${JSON.stringify(projection)}`,
                ),
            );
            await settled();
            await noError();
            assert(
                (await b.evaluate(`document.getElementById('status').textContent`)).includes(
                    'untrusted',
                ),
            );
            stage = 'explicit-trust';
            await click('trust');
            await settled();
            await noError();
            assert(
                (await b.evaluate(`document.getElementById('status').textContent`)).includes(
                    'current',
                ),
            );
            stage = 'canonical-native-wasm';
            await click('facts');
            await b.wait(() =>
                b.evaluate(
                    `document.getElementById('result').textContent.includes(${JSON.stringify(digest)})`,
                ),
            );
            await settled();
            await noError();
            const factsFile = path.join(b.downloadDir, 'layout.ltf');
            await b.wait(async () => {
                try {
                    return (await fs.stat(factsFile)).size === expected.length;
                } catch {
                    return false;
                }
            });
            assert(
                (await fs.readFile(factsFile)).equals(expected),
                'exact native LuaJIT / browser PUC canonical font/text/glyph/page/frame bytes',
            );
            stage = 'native-wasm-proof';
            await click('preflight');
            await settled();
            await noError();
            assert.deepEqual(
                JSON.parse(await b.evaluate(`document.getElementById('result').textContent`)),
                { pages: 1, blocked: 0, flags: [0] },
            );
            for (const [format, bytes, name] of [
                ['pdf', pdf, 'proof.pdf'],
                ['svg', svg, 'proof-1.svg'],
            ]) {
                await click(format);
                await settled();
                await noError();
                const file = path.join(b.downloadDir, name);
                await b.wait(async () => {
                    try {
                        return (await fs.stat(file)).size === bytes.length;
                    } catch {
                        return false;
                    }
                });
                assert(
                    (await fs.readFile(file)).equals(bytes),
                    'exact native LuaJIT / browser PUC ' + format + ' proof',
                );
            }
            stage = 'checked-frame';
            await click('resize');
            await settled();
            await noError();
            const graph = JSON.parse(
                await b.evaluate(`document.getElementById('graph').textContent`),
            );
            assert.equal(graph.frames[0].lengths[2].numerator, '5');
            await click('undo');
            await settled();
            await noError();
            assert.equal(await b.evaluate(`document.getElementById('source').value`), projection);
            stage = 'real-source-input';
            await click('source');
            await b.key('a', ['Control']);
            await b.type(projection.replace('Alpha', 'Edited'));
            await click('resize');
            await settled();
            assert(
                (await b.evaluate(`document.getElementById('error').textContent`)).includes(
                    'Apply the source draft first',
                ),
            );
            assert.equal(
                await b.evaluate(`document.getElementById('source').value`),
                projection.replace('Alpha', 'Edited'),
                'unsubmitted draft survives refused frame action',
            );
            await click('apply');
            await settled();
            await noError();
            assert.equal(
                await b.evaluate(`document.getElementById('source').value`),
                projection.replace('Alpha', 'Edited'),
            );
            await click('undo');
            await settled();
            await noError();
            assert.equal(await b.evaluate(`document.getElementById('source').value`), projection);
            stage = 'exact-source-export';
            await click('source-save');
            const saved = path.join(b.downloadDir, 'Crosshost.litryn');
            await b.wait(async () => {
                try {
                    return (await fs.stat(saved)).size === source.length;
                } catch {
                    return false;
                }
            });
            assert((await fs.readFile(saved)).equals(source));
            stage = 'four-page-independent-open';
            const editorialFile = path.join(scratch, 'Field Notes.litryn-project');
            await fs.writeFile(editorialFile, editorial.project);
            await b.activate();
            await b.files('#open', [editorialFile]);
            await b.wait(() =>
                b.evaluate(
                    `document.getElementById('source').value===${JSON.stringify(editorial.source.toString())}`,
                ),
            );
            await settled();
            await noError();
            assert(
                (await b.evaluate(`document.getElementById('status').textContent`)).includes(
                    'untrusted',
                ),
            );
            await click('trust');
            await settled();
            await noError();
            assert(
                (await b.evaluate(`document.getElementById('status').textContent`)).includes(
                    'current',
                ),
            );
            // Remove only this driver's prior downloaded artifacts before invoking the
            // same explicit downloads, so a prior result cannot satisfy the new check.
            await fs.unlink(factsFile);
            await click('facts');
            await settled();
            await noError();
            await b.wait(async () => {
                try {
                    return (await fs.stat(factsFile)).size === editorial.expected.length;
                } catch {
                    return false;
                }
            });
            assert(
                (await fs.readFile(factsFile)).equals(editorial.expected),
                'four-page exact native/Wasm facts including image and parent geometry',
            );
            await click('preflight');
            await settled();
            await noError();
            assert.deepEqual(
                JSON.parse(await b.evaluate(`document.getElementById('result').textContent`)),
                { pages: 4, blocked: 0, flags: Array(18).fill(0) },
            );
            await fs.unlink(path.join(b.downloadDir, 'proof.pdf'));
            await fs.unlink(path.join(b.downloadDir, 'proof-1.svg'));
            for (const [id, bytes, name, page] of [
                ['pdf', editorial.pdf, 'proof.pdf', null],
                ...editorial.svg.map((bytes, i) => ['svg', bytes, `proof-${i + 1}.svg`, i + 1]),
            ]) {
                if (page !== null) {
                    await click('proof-page');
                    await b.key('a', ['Control']);
                    await b.type(String(page));
                }
                await click(id);
                await settled();
                await noError();
                const file = path.join(b.downloadDir, name);
                await b.wait(async () => {
                    try {
                        return (await fs.stat(file)).size === bytes.length;
                    } catch {
                        return false;
                    }
                });
                assert(
                    (await fs.readFile(file)).equals(bytes),
                    'four-page native/Wasm proof ' + name,
                );
            }
            stage = 'readable-four-page-open';
            const readableFile = path.join(scratch, 'Field Notes readable.litryn-project');
            await fs.writeFile(readableFile, editorial.readable.project);
            await b.activate();
            await b.files('#open', [readableFile]);
            await b.wait(() =>
                b.evaluate(
                    `document.getElementById('source').value===${JSON.stringify(editorial.readable.source.toString())}`,
                ),
            );
            await settled();
            await noError();
            assert(
                (await b.evaluate(`document.getElementById('status').textContent`)).includes(
                    'untrusted',
                ),
            );
            await click('trust');
            await settled();
            await noError();
            assert(
                (await b.evaluate(`document.getElementById('status').textContent`)).includes(
                    'current',
                ),
            );
            await fs.unlink(factsFile);
            await click('facts');
            await settled();
            await noError();
            await b.wait(async () => {
                try {
                    return (await fs.stat(factsFile)).size === editorial.expected.length;
                } catch {
                    return false;
                }
            });
            assert(
                (await fs.readFile(factsFile)).equals(editorial.expected),
                'four-page source: exact native/Wasm facts equal the first native session',
            );
            await fs.unlink(path.join(b.downloadDir, 'proof.pdf'));
            await click('pdf');
            await settled();
            await noError();
            await b.wait(async () => {
                try {
                    return (
                        (await fs.stat(path.join(b.downloadDir, 'proof.pdf'))).size ===
                        editorial.pdf.length
                    );
                } catch {
                    return false;
                }
            });
            assert(
                (await fs.readFile(path.join(b.downloadDir, 'proof.pdf'))).equals(editorial.pdf),
                'readable four-page native/Wasm PDF',
            );
            // A file of any size opens: a source past 8 MiB, its last 9 MiB a comment.
            stage = 'large-open';
            const largeSource = Buffer.concat([
                Buffer.from('\\paginate(t){Large.}\n-- '),
                Buffer.alloc(9 * 1048576, 'x'),
                Buffer.from('\n'),
            ]);
            const largeFile = path.join(scratch, 'Large.litryn');
            await fs.writeFile(largeFile, largeSource);
            await b.files('#open', [largeFile]);
            await b.wait(() =>
                b.evaluate(
                    `document.getElementById('source').value.length===${largeSource.length}`,
                ),
            );
            await settled();
            await noError();
            console.log(
                JSON.stringify({
                    browser: b.version,
                    fourPageExactFactsProof: true,
                    readableFourPageExactFactsProof: true,
                    editorialFactsBytes: editorial.expected.length,
                    editorialPdfBytes: editorial.pdf.length,
                    sdkVersion: 1,
                    independentHost: true,
                    actualWasm: true,
                    nativeLuaJitPucExactFacts: true,
                    nativeLuaJitPucExactProof: true,
                    pdfBytes: pdf.length,
                    svgBytes: svg.length,
                    factsBytes: expected.length,
                    digest,
                    sourceBomCrLfExact: true,
                    trust: true,
                    realSourceInput: true,
                    checkedFrame: true,
                    sharedUndo: true,
                    evidence: scratch,
                }),
            );
        } catch (error) {
            console.error(
                JSON.stringify({
                    stage,
                    evidence: scratch,
                    ui: await b
                        .evaluate(
                            `({error:document.getElementById('error')?.textContent,status:document.getElementById('status')?.textContent,result:document.getElementById('result')?.textContent})`,
                        )
                        .catch(() => null),
                }),
            );
            throw error;
        }
    });
} finally {
    await app.close();
}
