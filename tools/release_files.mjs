// Deploying the browser app to a static host so that releases stay reachable (docs/EDITOR_APP.md,
// "Serving the browser app"): a page keeps its release, and fetches its packs, faces and the rest
// of the release lazily, for as long as it stays open.
//
//   node tools/release_files.mjs deploy BUILD SITE
//       Copies the release BUILD holds (apps/editor/build.mjs --browser) into SITE additively:
//       first its hashed files and its list of them (release-HASH.json), then the files a page
//       starts from by name, index.html last, so no page is ever served a release whose files
//       are not all there. Earlier releases' files stay. SITE's releases.json records when each
//       release was deployed.
//   node tools/release_files.mjs prune SITE [--keep-days N] [--now ISO-TIME] [--dry-run]
//       Deletes each hashed file (and its compressed copies) that no kept release names, and the
//       lists of the releases not kept. A release is kept while it is current, and for N days
//       (default 30) after the release that replaced it was deployed: open tabs, and a first
//       visit racing a deploy before a service worker controls the page, still fetch from it.
import { createHash } from 'node:crypto';
import fs from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { contentNamed, releaseList, releaseListName } from '../apps/editor/served_form.mjs';

const LEDGER = 'releases.json';
// The files a page starts from by name, which a deploy replaces: index.html last.
const NAMED = ['manifest.json', 'browser-service.js', 'index.html'];
// Hashed and content-named files (an app chunk) with their compressed copies.
const hashed = (name) =>
    /\.[0-9a-f]{16}(\.[^.]+)?(\.(br|gz))?$/.test(name) ||
    contentNamed(name.replace(/\.(br|gz)$/, ''));

async function ledger(site) {
    try {
        return JSON.parse(await fs.readFile(path.join(site, LEDGER), 'utf8'));
    } catch (error) {
        if (error.code === 'ENOENT') return { releases: [] };
        throw error;
    }
}

/** Copies BUILD's release into SITE, keeping every file already there but the named ones. */
export async function deploy(build, site, now = new Date()) {
    const manifest = await fs.readFile(path.join(build, 'manifest.json'));
    const release = createHash('sha256').update(manifest).digest('hex');
    const list = releaseListName(release);
    const names = await fs.readdir(build);
    if (!names.includes(list)) throw Error(`${build} holds no list of its files (${list})`);
    await fs.mkdir(site, { recursive: true });
    // A file by name replaces the one there, and an earlier release's compressed copy of it goes
    // when this release has none.
    const copy = async (name) => {
        await fs.copyFile(path.join(build, name), path.join(site, name));
        if (hashed(name) || /\.(br|gz)$/.test(name)) return;
        for (const suffix of ['.br', '.gz'])
            if (!names.includes(name + suffix))
                await fs.rm(path.join(site, name + suffix), { force: true });
    };
    for (const name of names.filter(hashed)) await copy(name);
    await copy(list);
    const named = (n) => NAMED.some((m) => n === m || n === m + '.br' || n === m + '.gz');
    for (const name of names.filter((n) => !hashed(n) && !releaseList(n) && !named(n)))
        await copy(name);
    for (const name of NAMED)
        for (const suffix of ['.br', '.gz', ''])
            if (names.includes(name + suffix)) await copy(name + suffix);
    const record = await ledger(site);
    record.releases = record.releases.filter((r) => r.release !== release);
    record.releases.push({ release, deployed: now.toISOString() });
    await fs.writeFile(path.join(site, LEDGER), JSON.stringify(record, null, 1) + '\n');
    return release;
}

/** The files a prune deletes from SITE, and deletes them unless `dryRun`. */
export async function prune(site, { keepDays = 30, now = new Date(), dryRun = false } = {}) {
    const { releases } = await ledger(site);
    if (!releases.length) throw Error(`${site} records no release (${LEDGER})`);
    const limit = now.getTime() - keepDays * 86400000;
    // Current, or replaced less than keepDays ago.
    const kept = releases.filter(
        (r, i) => i === releases.length - 1 || Date.parse(releases[i + 1].deployed) >= limit,
    );
    const named = new Set();
    for (const { release } of kept) {
        const list = releaseListName(release);
        named.add(list);
        const files = JSON.parse(await fs.readFile(path.join(site, list), 'utf8')).files;
        for (const name of files) named.add(name);
    }
    const doomed = (await fs.readdir(site))
        .filter((name) => (hashed(name) || releaseList(name)) && !named.has(name))
        .sort();
    if (!dryRun) for (const name of doomed) await fs.unlink(path.join(site, name));
    if (!dryRun) {
        const record = { releases: kept };
        await fs.writeFile(path.join(site, LEDGER), JSON.stringify(record, null, 1) + '\n');
    }
    return doomed;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    const [command, ...rest] = process.argv.slice(2);
    const option = (flag) => {
        const at = rest.indexOf(flag);
        return at < 0 ? undefined : (rest.splice(at, flag === '--dry-run' ? 1 : 2)[1] ?? true);
    };
    if (command === 'deploy' && rest.length === 2) {
        console.log(`deployed release ${(await deploy(rest[0], rest[1])).slice(0, 16)}`);
    } else if (command === 'prune') {
        const keepDays = Number(option('--keep-days') ?? 30);
        const at = option('--now');
        const dryRun = option('--dry-run') === true;
        if (rest.length !== 1 || !Number.isFinite(keepDays) || keepDays < 0)
            throw Error(
                'usage: release_files.mjs prune SITE [--keep-days N] [--now ISO] [--dry-run]',
            );
        const doomed = await prune(rest[0], {
            keepDays,
            now: at ? new Date(at) : new Date(),
            dryRun,
        });
        for (const name of doomed) console.log((dryRun ? 'would delete ' : 'deleted ') + name);
    } else {
        console.error(
            'usage: release_files.mjs deploy BUILD SITE | prune SITE [--keep-days N] [--now ISO] [--dry-run]',
        );
        process.exit(2);
    }
}
