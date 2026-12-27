// Production app acceptance. OS lanes run serially and are never silently skipped.
import { spawn } from 'node:child_process';
import { requireDesktopIme } from './ime_platform_driver.mjs';
import { journeyArgv, journeyRuns, loadJourneys } from './journeys.mjs';
const worker =
    process.argv.find((a) => a.startsWith('--worker='))?.slice(9) ||
    'build-native-edit/litryn_editor_worker';
// The CLI the journeys that compile take; by default the one built beside the worker.
const cli = process.argv.find((a) => a.startsWith('--cli='))?.slice(6);
const osIme = process.argv.includes('--os-ime');
const suite = process.argv.find((a) => a.startsWith('--suite='))?.slice(8) ?? 'full';
const selectedBrowser = process.argv.find((a) => a.startsWith('--browser='))?.slice(10) ?? 'both';
if (!['unit', 'smoke', 'full'].includes(suite)) throw Error('Unknown acceptance suite');
if (!['google-chrome', 'firefox', 'both'].includes(selectedBrowser)) throw Error('Unknown browser');
if (osIme && suite !== 'full') throw Error('OS IME requires the explicit full platform suite');
if (suite === 'full' && selectedBrowser !== 'both')
    throw Error('Full acceptance requires both browsers');
if (osIme) requireDesktopIme();
// Every step runs even after a failure, so one stale assertion cannot hide the
// rest; the suite still fails and lists every failing step at the end.
let invocations = 0;
const failures = [];
async function run(command, args, extra = {}) {
    const start = Date.now();
    console.log(JSON.stringify({ command, args, started: new Date().toISOString() }));
    const child = spawn(command, args, { stdio: 'inherit', env: { ...process.env, ...extra } });
    const code = await new Promise((resolve) => {
        child.once('error', (error) => resolve(String(error)));
        child.once('exit', (exit, signal) => resolve(signal ?? exit));
    });
    console.log(JSON.stringify({ command, args, exit: code, elapsedMs: Date.now() - start }));
    invocations++;
    if (code !== 0) failures.push(`${command} ${args.join(' ')} exited ${code}`);
}
function finish(result) {
    const status = failures.length ? 'failed' : 'passed';
    for (const failure of failures) console.error(`FAILED: ${failure}`);
    console.log(JSON.stringify({ suite, status, invocations, failed: failures.length, ...result }));
    process.exit(failures.length ? 1 : 0);
}
await run('npm', ['--prefix', 'apps/editor', 'run', 'check']);
await run('npm', ['--prefix', 'apps/editor', 'run', 'format:check']);
await run('python3', ['tools/editor_protocol.py', '--check']);
await run('python3', ['tools/catalogue.py', '--check']);
for (const name of [
    'editor_browser_diagnostics_test',
    'editor_test_hooks',
    'editor_architecture',
    'editor_units',
    'native_hex',
    'native_packet',
    'native_paint_reuse',
    'ime_platform_guard',
    'editor_assets',
    'editor_served_form',
    'editor_wire',
    'editor_assembly',
    'editor_recovery_store',
    'editor_project',
    'editor_headings',
    'editor_code_source',
    'editor_vocabulary_source',
    'editor_adoption',
    'editor_transport',
    'editor_publishing',
    'editor_source_queue',
    'editor_render_schedule',
    'editor_responsiveness',
    'editor_publication',
    'editor_sections',
    'editor_archive_fixture',
    'editor_sections_native',
    'editor_continuation',
    'editor_clipboard',
    'editor_protocol',
    'editor_scoring',
    'editor_paragraph_composition',
    'editor_paragraph_mutation',
    'editor_publishing_host',
    'editor_object_edits',
    'editor_flow_host',
    'publishing_sdk',
    'publishing_typography',
    'publishing_paragraph_typography',
    'editor_host',
    'editor_update_host',
]) {
    await run(process.execPath, [`tests/${name}.mjs`, worker]);
}
// Smoke runs the smoke lane's journeys; full adds the acceptance lane's (tests/journeys.json), each
// on the native route in each browser it lists, and the host tests listed with no browser once.
const browsers = selectedBrowser === 'both' ? ['google-chrome', 'firefox'] : [selectedBrowser];
const lanes = suite === 'full' ? ['smoke', 'acceptance'] : ['smoke'];
for (const journey of suite === 'unit' ? [] : journeyRuns({ lanes, route: 'native' }))
    if (!journey.browser || browsers.includes(journey.browser))
        await run(process.execPath, [
            `tests/${journey.name}.mjs`,
            ...journeyArgv(journey, { worker, cli }),
        ]);
if (suite !== 'full') finish({ osIme: 'UNRUN', releaseMatrix: 'UNRUN' });
// Journeys no lane runs, each with the list's reason.
for (const { name, lane, reason } of loadJourneys())
    if (['measurement', 'manual'].includes(lane) && !(osIme && name === 'editor_ime_browser'))
        console.log(`UNRUN: ${name} (${lane}): ${reason}`);
if (osIme)
    for (const browser of ['chrome', 'firefox'])
        await run(process.execPath, [
            'tests/editor_ime_browser.mjs',
            `/tmp/litryn-editor-acceptance-${browser}-ime.json`,
            ...(browser === 'chrome' ? ['--chrome'] : []),
        ]);
else
    console.log(
        'UNRUN: real OS source/visual IME lanes; rerun with --os-ime for required platform acceptance.',
    );
finish({ osIme: osIme ? 'ran' : 'UNRUN' });
