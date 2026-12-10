// Production app acceptance. OS lanes run serially and are never silently skipped.
import path from 'node:path';
import { spawn } from 'node:child_process';
import { requireDesktopIme } from './ime_platform_driver.mjs';
const worker =
    process.argv.find((a) => a.startsWith('--worker='))?.slice(9) ||
    'build-native-edit/litryn_editor_worker';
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
for (const name of [
    'editor_browser_diagnostics_test',
    'editor_problem_names',
    'native_hex',
    'native_packet',
    'native_paint_reuse',
    'ime_platform_guard',
    'editor_assets',
    'editor_wire',
    'editor_assembly',
    'editor_recovery_store',
    'editor_project',
    'editor_headings',
    'editor_code_source',
    'editor_vocabulary_source',
    'editor_adoption',
    'editor_transport',
    'editor_settings',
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
    'editor_flow_host',
    'publishing_sdk',
    'publishing_typography',
    'publishing_paragraph_typography',
    'editor_host',
    'editor_update_host',
]) {
    await run(process.execPath, [`tests/${name}.mjs`, worker]);
}
if (suite !== 'full') {
    if (suite === 'smoke')
        for (const browser of selectedBrowser === 'both'
            ? ['google-chrome', 'firefox']
            : [selectedBrowser]) {
            for (const name of ['source', 'authoring', 'pages', 'vocabulary'])
                await run(process.execPath, [`tests/editor_${name}_browser.mjs`, worker, browser]);
        }
    finish({ osIme: 'UNRUN', releaseMatrix: 'UNRUN' });
}
// The Firefox driver's own navigation and dropped-command diagnostics.
await run(process.execPath, ['tests/editor_navigation_browser.mjs', 'firefox']);
for (const browser of ['google-chrome', 'firefox'])
    await run(process.execPath, ['tests/editor_settings_readiness_browser.mjs', worker, browser]);
for (const browser of ['google-chrome', 'firefox'])
    for (const name of [
        'paragraph_controls',
        'publishing',
        'authoring',
        'pages',
        'workspace',
        'interaction',
        'source',
        'format',
        'repair',
        'recovery',
        'network',
        'files',
        'queue',
        'continuation',
        'refresh',
        'viewport',
        'repeat',
        'search',
        'shell',
        'history',
        'clipboard',
        'typography',
        'scoring',
        'typography_queue',
        'typography_recovery',
        'profiles',
        'prose',
        'prose_capacity',
        'publication_reuse',
        'readiness',
        'transfer_drain',
    ])
        await run(process.execPath, [`tests/editor_${name}_browser.mjs`, worker, browser]);
await run(process.execPath, ['tests/editor_paint_differences.mjs', worker]);
await run(process.execPath, ['tests/editor_save_controls.mjs', worker]);
for (const browser of ['google-chrome', 'firefox'])
    for (const policy of [[], ['--fit-aware']])
        await run(process.execPath, [
            'tests/editor_hyphenation_browser.mjs',
            worker,
            browser,
            process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
            process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
            ...policy,
        ]);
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
