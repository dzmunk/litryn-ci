// Linux-only test observer. PSS is sampled once per unique process, not added to
// overlapping JS/Wasm/native allocator totals. The root includes this harness.
import fs from 'node:fs/promises';
export async function processMemory(root = process.pid) {
    if (process.platform !== 'linux') throw Error('Process-memory observer requires Linux procfs');
    const unavailable = {},
        children = new Map();
    const absent = (error) => {
        if (!['ENOENT', 'ESRCH', 'EACCES'].includes(error.code)) throw error;
        unavailable[error.code] = (unavailable[error.code] || 0) + 1;
    };
    // /task/PID/children covers only the main thread. A PPid census also includes
    // browser processes forked by other threads; inspect each process exactly once.
    const entries = (await fs.readdir('/proc')).filter((name) => /^[1-9][0-9]*$/.test(name));
    if (entries.length > 16384) throw Error('Process census bound exceeded');
    for (const entry of entries) {
        try {
            const stat = await fs.readFile(`/proc/${entry}/stat`, 'utf8');
            const parent = Number(stat.slice(stat.lastIndexOf(')') + 2).split(' ')[1]);
            if (!Number.isSafeInteger(parent) || parent < 0) throw Error('Invalid process parent');
            const siblings = children.get(parent) || [];
            siblings.push(Number(entry));
            children.set(parent, siblings);
        } catch (error) {
            absent(error);
        }
    }
    const pending = [root],
        seen = new Set(),
        rows = [];
    while (pending.length) {
        const pid = pending.pop();
        if (seen.has(pid)) continue;
        seen.add(pid);
        if (seen.size > 256) throw Error('Process observer bound exceeded');
        pending.push(...(children.get(pid) || []));
        try {
            const [memory, command] = await Promise.all([
                fs.readFile(`/proc/${pid}/smaps_rollup`, 'utf8'),
                fs.readFile(`/proc/${pid}/cmdline`, 'utf8'),
            ]);
            const field = (name) =>
                Number(memory.match(new RegExp(`^${name}:\\s+(\\d+) kB$`, 'm'))?.[1] || 0) * 1024;
            const group =
                pid === root
                    ? 'node-host-and-harness'
                    : command.includes('litryn_editor_worker')
                      ? 'native-worker-and-providers'
                      : /chrome|chromium|firefox/.test(command)
                        ? 'browser'
                        : 'auxiliary';
            rows.push({
                pid,
                group,
                rss: field('Rss'),
                pss: field('Pss'),
                private: field('Private_Clean') + field('Private_Dirty'),
            });
        } catch (error) {
            absent(error);
        }
    }
    if (!rows.some((row) => row.pid === root)) throw Error('Root process memory is unavailable');
    const groups = {};
    for (const row of rows) {
        const g = (groups[row.group] ??= { processes: 0, rss: 0, pss: 0, private: 0 });
        g.processes++;
        for (const k of ['rss', 'pss', 'private']) g[k] += row[k];
    }
    return {
        groups,
        unavailable,
        censusProcesses: entries.length,
        node: process.memoryUsage(),
        processes: rows.length,
        pss: rows.reduce((n, r) => n + r.pss, 0),
    };
}
