// Linux filesystem adapter for canonical source-first projects. The byte format
// itself is portable; this qualified adapter pins directory handles via procfs
// and never follows a package-controlled symlink. No evaluation or network I/O.
import fs from 'node:fs/promises';
import { constants } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { randomUUID } from 'node:crypto';
import {
    readProjectEntries,
    encodeProject,
    decodeProject,
    PROJECT_LIMIT,
    PROJECT_ENTRY_COUNT,
    PROJECT_ENTRY_LIMIT,
    projectEntryAllowed,
} from '../apps/editor/host/project.mjs';

const fail = (message) => {
    throw Error('Project directory: ' + message);
};
const proc = (handle) => `/proc/self/fd/${handle.fd}`;
const requireLinux = () => {
    if (process.platform !== 'linux') fail('this filesystem adapter is qualified only on Linux');
};
async function directory(name) {
    requireLinux();
    return fs.open(name, constants.O_RDONLY | constants.O_DIRECTORY | constants.O_NOFOLLOW);
}
async function readBounded(name, cap) {
    requireLinux();
    const handle = await fs.open(
        name,
        constants.O_RDONLY | constants.O_NOFOLLOW | constants.O_NONBLOCK,
    );
    try {
        const before = await handle.stat();
        if (!before.isFile() || before.size > cap) fail('nonregular or oversized file');
        const bytes = Buffer.alloc(before.size);
        let at = 0;
        while (at < bytes.length) {
            const { bytesRead } = await handle.read(bytes, at, bytes.length - at, at);
            if (!bytesRead) fail('file shortened while reading');
            at += bytesRead;
        }
        const extra = await handle.read(Buffer.alloc(1), 0, 1, at),
            after = await handle.stat();
        if (
            extra.bytesRead ||
            before.size !== after.size ||
            before.mtimeMs !== after.mtimeMs ||
            before.ctimeMs !== after.ctimeMs
        )
            fail('file changed while reading');
        return bytes;
    } finally {
        await handle.close();
    }
}
export async function readProjectDirectory(name) {
    const root = await directory(path.resolve(name)),
        handles = [root],
        files = [];
    let total = 0;
    try {
        async function scan(handle, prefix) {
            const entries = await fs.opendir(proc(handle));
            for await (const entry of entries) {
                // Git metadata belongs to the caller's workspace, never the package.
                if (!prefix && entry.name === '.git') continue;
                const relative = prefix + entry.name;
                if (
                    !prefix &&
                    ['fonts', 'licenses', 'libraries', 'assets', 'catalogue'].includes(entry.name)
                ) {
                    const child = await directory(proc(handle) + '/' + entry.name);
                    handles.push(child);
                    await scan(child, entry.name + '/');
                    continue;
                }
                if (!projectEntryAllowed(relative) || !entry.isFile())
                    fail('unlisted path or nonregular entry: ' + relative);
                if (files.length >= PROJECT_ENTRY_COUNT) fail('entry count');
                const source = proc(handle) + '/' + entry.name,
                    stat = await fs.lstat(source);
                if (!stat.isFile() || stat.size > PROJECT_ENTRY_LIMIT)
                    fail('entry type or size: ' + relative);
                total += stat.size;
                if (total > PROJECT_LIMIT) fail('aggregate bytes limit');
                files.push({ relative, source, size: stat.size });
            }
        }
        await scan(root, '');
        const entries = new Map();
        for (const file of files) {
            const bytes = await readBounded(file.source, file.size);
            if (bytes.length !== file.size) fail('entry changed before reading');
            entries.set(file.relative, bytes);
        }
        return await readProjectEntries(entries);
    } finally {
        for (const handle of handles.reverse()) await handle.close();
    }
}

// Files become visible through an exclusive hard-link only after the complete
// bytes have been flushed. An existing destination (including a link) is never
// replaced. The random temporary file is always owned by this call.
async function publishFile(parent, name, bytes) {
    const temporary = '.litryn-write-' + randomUUID(),
        base = proc(parent);
    const handle = await fs.open(
        base + '/' + temporary,
        constants.O_WRONLY | constants.O_CREAT | constants.O_EXCL | constants.O_NOFOLLOW,
        0o600,
    );
    try {
        await handle.writeFile(bytes);
        await handle.sync();
        await fs.link(base + '/' + temporary, base + '/' + name);
        await parent.sync();
    } finally {
        await handle.close();
        await fs.unlink(base + '/' + temporary);
    }
}
async function writeBoundedFile(name, bytes, limit) {
    if (!(bytes instanceof Uint8Array) || bytes.length > limit) fail('output bytes limit');
    const copy = Buffer.from(bytes);
    const output = path.resolve(name),
        parent = await directory(path.dirname(output));
    try {
        await publishFile(parent, path.basename(output), copy);
    } finally {
        await parent.close();
    }
}
export async function writeProjectFile(name, bytes) {
    return writeBoundedFile(name, bytes, PROJECT_LIMIT);
}
// The same exclusive staging boundary serves complete native proof artifacts, of any size.
// It does not validate layout or turn a file write into source-save authority.
export async function writeOutputFile(name, bytes) {
    return writeBoundedFile(name, bytes, Number.MAX_SAFE_INTEGER);
}

export async function writeProjectDirectory(name, project) {
    const checked = await readProjectEntries(project.entries);
    const output = path.resolve(name),
        parent = await directory(path.dirname(output)),
        base = proc(parent),
        leaf = path.basename(output);
    let root;
    const children = [];
    try {
        await fs.mkdir(base + '/' + leaf, { mode: 0o700 });
        root = await directory(base + '/' + leaf);
        const owners = new Map([['', root]]);
        for (const [entry, bytes] of checked.entries) {
            if (entry === 'project.json') continue;
            const slash = entry.indexOf('/'),
                sub = slash < 0 ? '' : entry.slice(0, slash),
                file = slash < 0 ? entry : entry.slice(slash + 1);
            if (!owners.has(sub)) {
                await fs.mkdir(proc(root) + '/' + sub, { mode: 0o700 });
                const child = await directory(proc(root) + '/' + sub);
                children.push(child);
                owners.set(sub, child);
            }
            await publishFile(owners.get(sub), file, bytes);
        }
        // No reader can admit a partially written directory: the exact checked
        // manifest is published last. Existing directories are always refused.
        await publishFile(root, 'project.json', checked.entries.get('project.json'));
        await parent.sync();
    } finally {
        for (const child of children.reverse()) await child.close();
        if (root) await root.close();
        // A filesystem failure can leave this newly created, incomplete directory.
        // Preserve it for inspection; never recursively remove a path another caller
        // might have changed. Without the final manifest it is not an admitted project.
        await parent.close();
    }
}
export async function readProjectFile(name) {
    return decodeProject(await readBounded(path.resolve(name), PROJECT_LIMIT));
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    try {
        const [command, input, output, ...extra] = process.argv.slice(2);
        if (
            !input ||
            !output ||
            extra.length ||
            !['pack', 'unpack', 'extract-source'].includes(command)
        )
            fail(
                'usage: node tools/project.mjs pack DIRECTORY FILE.litryn-project | unpack FILE.litryn-project DIRECTORY | extract-source FILE.litryn-project FILE.litryn',
            );
        const project =
            command === 'pack' ? await readProjectDirectory(input) : await readProjectFile(input);
        if (command === 'unpack') await writeProjectDirectory(output, project);
        else
            await writeProjectFile(
                output,
                command === 'pack'
                    ? await encodeProject(project)
                    : project.entries.get('source.litryn'),
            );
        console.log(
            JSON.stringify({
                operation: command,
                output: path.resolve(output),
                source: project.manifest.source.sha256,
                missing: project.missing,
                layoutValidated: false,
                evaluation: false,
            }),
        );
    } catch (error) {
        console.error(String(error.message));
        process.exitCode = 1;
    }
}
