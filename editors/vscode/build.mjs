// Writes litryn.vsix, which `code --install-extension` installs: the extension with what it
// imports in one file, the files package.json names, and the licences.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { crc32 } from 'node:zlib';
import { build } from 'esbuild';

const here = path.dirname(fileURLToPath(import.meta.url));
const read = (...name) => fs.readFileSync(path.join(here, ...name));

/** A zip archive of `files`, each a name and its bytes, stored as they are. */
function zip(files) {
    const parts = [],
        directory = [];
    let at = 0;
    for (const [name, data] of files) {
        const spelled = Buffer.from(name),
            local = Buffer.alloc(30),
            entry = Buffer.alloc(46);
        local.writeUInt32LE(0x04034b50, 0);
        local.writeUInt16LE(20, 4); // The version that reads it, 2.0.
        local.writeUInt16LE(0x21, 12); // 1 January 1980: equal files make equal archives.
        local.writeUInt32LE(crc32(data), 14);
        local.writeUInt32LE(data.length, 18);
        local.writeUInt32LE(data.length, 22);
        local.writeUInt16LE(spelled.length, 26);
        entry.writeUInt32LE(0x02014b50, 0);
        entry.writeUInt16LE(20, 4);
        local.copy(entry, 6, 4); // From here an entry of the directory says the same.
        entry.writeUInt32LE(at, 42);
        parts.push(local, spelled, data);
        directory.push(entry, spelled);
        at += local.length + spelled.length + data.length;
    }
    const listed = Buffer.concat(directory),
        end = Buffer.alloc(22);
    end.writeUInt32LE(0x06054b50, 0);
    end.writeUInt16LE(files.length, 8);
    end.writeUInt16LE(files.length, 10);
    end.writeUInt32LE(listed.length, 12);
    end.writeUInt32LE(at, 16);
    return Buffer.concat([...parts, listed, end]);
}

const manifest = JSON.parse(read('package.json'));
const { outputFiles, metafile } = await build({
    absWorkingDir: here,
    entryPoints: ['extension.ts'],
    outfile: manifest.main,
    bundle: true,
    minify: true,
    platform: 'node',
    format: 'cjs',
    target: 'node20',
    external: ['vscode'],
    metafile: true,
    write: false,
});
const packages = new Set(
    Object.keys(metafile.inputs).flatMap(
        (file) => /^node_modules\/(?:@[^/]+\/)?[^/]+/.exec(file) ?? [],
    ),
);
const licences = [...packages].sort().map((directory) => {
    const { name, version } = JSON.parse(read(directory, 'package.json')),
        file = fs.readdirSync(path.join(here, directory)).find((f) => /^licen[cs]e/i.test(f));
    if (!file) throw Error(`${name} has no licence file`);
    return `${name} ${version}\n\n${read(directory, file)}`;
});
const { languages, grammars } = manifest.contributes;
const files = [
    ['package.json', read('package.json')],
    [manifest.main, outputFiles[0].contents],
    ...[languages[0].configuration, grammars[0].path].map((name) => [name, read(name)]),
    ['LICENSE.txt', read('../../LICENSE')],
    ['LICENSES.txt', Buffer.from(licences.join('\n\n'))],
];
fs.writeFileSync(
    path.join(here, 'litryn.vsix'),
    zip(files.map(([name, data]) => [path.posix.join('extension', name), Buffer.from(data)])),
);
