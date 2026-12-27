// The one list of browser journeys and of the host tests run against the built editor
// (tests/journeys.json; docs/VALIDATION.md "Journey list"): every runner takes its runs and each
// run's arguments from here. Each entry names tests/<name>.mjs and gives
//
// - lane: `smoke` (editor-app --suite smoke and full), `acceptance` (editor-app --suite full),
//   `browser-engine` (editor-browser), `measurement` or `manual` (run by hand; `reason` says why
//   and by what);
// - browsers: default both; one browser needs a `reason`; [] runs once with no browser;
// - routes: default ["native"]; a smoke or acceptance journey's `wasm` run belongs to the
//   browser-engine lane, which builds the browser app;
// - args: default ["{worker}", "{browser}"]; {worker} {cli} {browser} {route} {app} {inspection}
//   {browser_app} {output} name the native worker, the CLI beside it, the run's browser and
//   route, the editor assets, the inspection reader, the browser app (LITRYN_EDITOR_ASSETS,
//   LITRYN_INSPECTION_ASSETS, LITRYN_BROWSER_ASSETS) and a fresh output file in --output-dir;
// - seconds: one run's typical time on the second machine (its slowest browser and route).
//
//   node tests/journeys.mjs check
//   node tests/journeys.mjs runs [--lane L]... [--browser B] [--route R] [--name N]... [--json
//       --worker W [--cli C] [--output-dir D]]
//   node tests/journeys.mjs argv NAME BROWSER ROUTE --worker W [--cli C] [--output-dir D]
//
// `runs` prints one line per run, `NAME BROWSER ROUTE LANE SECONDS` (BROWSER `-` for a run with
// no browser), or with --json each run with its arguments. `argv` prints one run's arguments, one
// per line, and refuses a run the list does not hold. `check` requires every tests/*_browser.mjs
// and tests/*_journey.mjs to be listed once, unless another test imports it as a module; every
// other tests/*.mjs to be run from a list (this one, the unit list in tests/editor_acceptance.mjs,
// CMake's tests or tools/validate.py) or imported as a module, so that none fails unseen; and
// every read of a page's activity to name the session's publication (awaitPublication) or say
// it is no wait for the current page.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const tests = path.dirname(fileURLToPath(import.meta.url));
const BROWSERS = ['google-chrome', 'firefox'];
const ROUTES = ['native', 'wasm'];
const RUN_LANES = ['smoke', 'acceptance', 'browser-engine'];
const LANES = [...RUN_LANES, 'measurement', 'manual'];
const TOKENS = ['worker', 'cli', 'browser', 'route', 'app', 'inspection', 'browser_app', 'output'];
const FIELDS = ['name', 'lane', 'browsers', 'routes', 'args', 'seconds', 'reason'];

function fail(message) {
    throw Error(`tests/journeys.json: ${message}`);
}

function validate(entry, seen) {
    const { name, lane } = entry;
    if (typeof name !== 'string' || !/^[a-z0-9_]+$/.test(name)) fail(`bad name ${name}`);
    if (seen.has(name)) fail(`${name} is listed twice`);
    seen.add(name);
    for (const field of Object.keys(entry))
        if (!FIELDS.includes(field)) fail(`${name}: unknown field ${field}`);
    if (!fs.existsSync(path.join(tests, `${name}.mjs`))) fail(`${name}: no tests/${name}.mjs`);
    if (!LANES.includes(lane)) fail(`${name}: unknown lane ${lane}`);
    if (!RUN_LANES.includes(lane)) {
        if (typeof entry.reason !== 'string' || !entry.reason)
            fail(`${name}: a ${lane} journey says why no lane runs it`);
        for (const field of ['browsers', 'routes', 'args', 'seconds'])
            if (field in entry) fail(`${name}: a ${lane} journey has no ${field}`);
        return;
    }
    const browsers = entry.browsers ?? BROWSERS,
        routes = entry.routes ?? ['native'];
    if (!Array.isArray(browsers) || browsers.some((b) => !BROWSERS.includes(b)))
        fail(`${name}: bad browsers`);
    if (new Set(browsers).size !== browsers.length) fail(`${name}: a browser listed twice`);
    if (browsers.length === 1 && !entry.reason) fail(`${name}: one browser needs a reason`);
    if (browsers.length !== 1 && 'reason' in entry) fail(`${name}: a reason without a restriction`);
    if (!Array.isArray(routes) || !routes.length || routes.some((r) => !ROUTES.includes(r)))
        fail(`${name}: bad routes`);
    if (new Set(routes).size !== routes.length) fail(`${name}: a route listed twice`);
    const args = entry.args ?? ['{worker}', '{browser}'];
    if (!Array.isArray(args)) fail(`${name}: bad args`);
    for (const arg of args)
        for (const [, token] of String(arg).matchAll(/\{([a-z_]+)\}/g))
            if (!TOKENS.includes(token)) fail(`${name}: unknown argument {${token}}`);
    if (!browsers.length && args.some((a) => a.includes('{browser}')))
        fail(`${name}: a run with no browser takes no {browser}`);
    if (routes.length > 1 && !args.includes('{route}'))
        fail(`${name}: a journey on two routes takes {route}`);
    if (!Number.isInteger(entry.seconds) || entry.seconds <= 0)
        fail(`${name}: seconds is a whole positive number`);
}

/** The validated list, in run order. */
export function loadJourneys() {
    const list = JSON.parse(fs.readFileSync(path.join(tests, 'journeys.json'), 'utf8'));
    if (!Array.isArray(list.journeys)) fail('no journeys');
    const seen = new Set();
    for (const entry of list.journeys) validate(entry, seen);
    return list.journeys;
}

/** The runs the list holds, in its order: each entry's routes, then its browsers. A smoke or
 * acceptance journey's wasm run is in the browser-engine lane. Filters: lanes, browser (a run
 * with no browser passes every browser filter), route, names. */
export function journeyRuns({ lanes, browser, route, names } = {}) {
    const runs = [];
    for (const entry of loadJourneys()) {
        if (!RUN_LANES.includes(entry.lane)) continue;
        if (names?.length && !names.includes(entry.name)) continue;
        for (const r of entry.routes ?? ['native']) {
            const lane = r === 'wasm' ? 'browser-engine' : entry.lane;
            if (lanes?.length && !lanes.includes(lane)) continue;
            if (route && r !== route) continue;
            const browsers = entry.browsers ?? BROWSERS;
            for (const b of browsers.length ? browsers : [null]) {
                if (browser && b && b !== browser) continue;
                runs.push({ name: entry.name, browser: b, route: r, lane, seconds: entry.seconds });
            }
        }
    }
    return runs;
}

/** One run's arguments after tests/<name>.mjs. paths: worker, cli (default the CLI beside the
 * worker), outputDir; the assets come from the environment the journeys read. */
export function journeyArgv(run, paths) {
    const entry = loadJourneys().find((e) => e.name === run.name);
    const values = {
        worker: paths.worker,
        cli: paths.cli || (paths.worker && path.join(path.dirname(paths.worker), 'litryn')),
        browser: run.browser,
        route: run.route,
        app: process.env.LITRYN_EDITOR_ASSETS,
        inspection: process.env.LITRYN_INSPECTION_ASSETS,
        browser_app: process.env.LITRYN_BROWSER_ASSETS,
        output:
            paths.outputDir &&
            path.join(paths.outputDir, `${run.name}-${run.route}-${run.browser ?? 'none'}.jsonl`),
    };
    const why = {
        worker: '--worker',
        cli: '--cli',
        app: 'LITRYN_EDITOR_ASSETS',
        inspection: 'LITRYN_INSPECTION_ASSETS',
        browser_app: 'LITRYN_BROWSER_ASSETS',
        output: '--output-dir',
    };
    return (entry.args ?? ['{worker}', '{browser}']).map((arg) =>
        arg.replace(/\{([a-z_]+)\}/g, (_, token) => {
            if (!values[token]) throw Error(`${run.name} needs ${why[token] ?? token}`);
            return values[token];
        }),
    );
}

/** Every read of a page's activity outside the driver names the session's publication too, or
 * says it is no wait for the current page: a page that is merely active may be the one an edit is
 * replacing, with no caret (tests/editor_browser_driver.mjs `awaitPublication`). */
function checkPageWaits() {
    const weak = [];
    for (const file of fs.readdirSync(tests).filter((f) => f.endsWith('.mjs'))) {
        if (file === 'editor_browser_driver.mjs' || file === 'journeys.mjs') continue;
        const lines = fs.readFileSync(path.join(tests, file), 'utf8').split('\n');
        lines.forEach((line, i) => {
            if (
                line.includes('isActive()') &&
                !line.includes('identity.publication') &&
                !lines.slice(Math.max(0, i - 20), i).some((l) => l.includes(NOT_A_WAIT))
            )
                weak.push(`${file}:${i + 1}`);
        });
    }
    if (weak.length)
        throw Error(
            `tests: a page's activity read with no publication (wait with awaitPublication): ${weak.join(', ')}`,
        );
}
const NOT_A_WAIT = '// Not a wait for the current page:';

/** Every journey file listed once, or imported by another test as a module; every other test file
 * run from a list or imported. */
function checkJourneys() {
    const listed = new Set(loadJourneys().map((e) => e.name));
    const files = fs.readdirSync(tests).filter((f) => f.endsWith('.mjs'));
    const imported = new Set();
    for (const file of files)
        for (const [, name] of fs
            .readFileSync(path.join(tests, file), 'utf8')
            .matchAll(/(?:from |import\()'\.\/([a-z0-9_]+)\.mjs'/g))
            imported.add(name);
    const names = files.map((f) => f.slice(0, -4));
    const missing = names.filter(
        (n) => /_(browser|journey)$/.test(n) && !listed.has(n) && !imported.has(n),
    );
    if (missing.length) fail(`not listed: ${missing.join(', ')}`);
    const run = runFromLists();
    const unrun = names.filter((n) => !listed.has(n) && !run.has(n) && !imported.has(n));
    if (unrun.length)
        throw Error(
            `tests: run from no list and imported by no test, so a failure there goes unseen (list it, as a measurement or manual journey where no lane runs it): ${unrun.join(', ')}`,
        );
    return listed.size;
}

/** The test files the other runners name, as tests/<name>.mjs or by their quoted name: the unit
 * list in tests/editor_acceptance.mjs, CMake's tests and tools/validate.py's gates. */
function runFromLists() {
    const root = path.dirname(tests),
        cmake = path.join(root, 'cmake');
    const runners = [
        path.join(tests, 'editor_acceptance.mjs'),
        path.join(root, 'tools', 'validate.py'),
        path.join(root, 'CMakeLists.txt'),
        ...fs
            .readdirSync(cmake)
            .filter((f) => f.endsWith('.cmake'))
            .map((f) => path.join(cmake, f)),
    ];
    const named = new Set();
    for (const runner of runners)
        for (const [, file, word] of fs
            .readFileSync(runner, 'utf8')
            .matchAll(/tests\/([a-z0-9_]+)\.mjs|['"]([a-z0-9_]+)['"]/g))
            named.add(file ?? word);
    return named;
}

function options(argv) {
    const result = { lanes: [], names: [], positional: [] };
    for (let i = 0; i < argv.length; i++) {
        const [flag, inline] = argv[i].split(/=(.*)/s);
        const value = () => inline ?? argv[++i];
        if (flag === '--lane') result.lanes.push(value());
        else if (flag === '--name') result.names.push(value());
        else if (flag === '--browser') result.browser = value();
        else if (flag === '--route') result.route = value();
        else if (flag === '--worker') result.worker = value();
        else if (flag === '--cli') result.cli = value();
        else if (flag === '--output-dir') result.outputDir = value();
        else if (flag === '--json') result.json = true;
        else if (flag.startsWith('--')) throw Error(`unknown option ${flag}`);
        else result.positional.push(argv[i]);
    }
    for (const lane of result.lanes) if (!LANES.includes(lane)) throw Error(`unknown lane ${lane}`);
    return result;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
    const [command, ...rest] = process.argv.slice(2);
    const o = options(rest);
    if (command === 'check') {
        checkPageWaits();
        console.log(
            `PASS: ${checkJourneys()} journeys listed; every journey file is listed; every test file is run from a list or imported; every page wait names its publication`,
        );
    } else if (command === 'runs') {
        const runs = journeyRuns(o);
        if (o.json)
            console.log(JSON.stringify(runs.map((run) => ({ ...run, argv: journeyArgv(run, o) }))));
        else
            for (const r of runs)
                console.log(`${r.name} ${r.browser ?? '-'} ${r.route} ${r.lane} ${r.seconds}`);
    } else if (command === 'argv' && o.positional.length === 3) {
        const [name, browser, route] = o.positional;
        const run = journeyRuns({ names: [name], route }).find(
            (r) => (r.browser ?? '-') === browser,
        );
        if (!run) {
            console.error(`tests/journeys.json holds no run of ${name} in ${browser} on ${route}`);
            process.exit(3);
        }
        for (const arg of journeyArgv(run, o)) console.log(arg);
    } else {
        console.error(fs.readFileSync(fileURLToPath(import.meta.url), 'utf8').split('\n\n')[0]);
        process.exit(2);
    }
}
