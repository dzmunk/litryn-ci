// The component kit's gallery (the editor's address with #kit), driven as a person does: pointer and
// keyboard on every control, every state, the accessible names, and both themes. The gallery opens
// no session; this journey proves the kit's behaviour, not a document's.
//
//   node tests/editor_kit_browser.mjs <worker> <browser> [<screenshot-dir>]
import fs from 'node:fs/promises';
import path from 'node:path';
import { launchEditor } from '../tools/editor.mjs';
import { withEditorBrowser, check, commitChoice } from './editor_browser_driver.mjs';
import { hook, hookKey, jsHook, jsHookKey } from './editor_hooks.mjs';
const [worker = 'build-native-edit/litryn_editor_worker', browser = 'google-chrome', shots = ''] =
    process.argv.slice(2);
const app = await launchEditor({
    worker,
    editorAssets: process.env.LITRYN_EDITOR_ASSETS || 'build-editor-app',
    inspectionAssets: process.env.LITRYN_INSPECTION_ASSETS || 'build-native-inspection-wasm',
    family: 'Tinos',
    fonts: ['Regular', 'Bold', 'Italic', 'BoldItalic'].map((face) =>
        path.join('dependencies/fonts/tinos', `Tinos-${face}.ttf`),
    ),
});
const tag = /firefox/.test(browser) ? 'firefox' : 'chrome';
try {
    await withEditorBrowser(browser, async (b) => {
        await b.viewport(1440, 900);
        await b.navigate(`${app.url}#kit`);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('kit.gallery')})`));
        const click = async (selector) => {
            await b.reveal(selector);
            try {
                await b.clickElement(selector);
            } catch (error) {
                // Say what stands over the control instead.
                const over = await b.evaluate(
                    `(()=>{const e=document.querySelector(${JSON.stringify(selector)});if(!e)return 'absent';const r=e.getBoundingClientRect(),h=document.elementFromPoint(r.x+r.width/2,r.y+r.height/2);return JSON.stringify({box:[r.x,r.y,r.width,r.height],hit:h?.outerHTML.slice(0,160)??null});})()`,
                );
                throw Error(`${selector}: ${over}: ${error.message}`);
            }
        };
        const q = (selector, expression) =>
            b.evaluate(
                `(()=>{const e=document.querySelector(${JSON.stringify(selector)});return ${expression};})()`,
            );
        const log = (text) =>
            b.wait(() =>
                b.evaluate(
                    `document.querySelector(${jsHook('kit.log')}).textContent===${JSON.stringify(text)}`,
                ),
            );
        const focused = (selector) =>
            b.wait(() =>
                b.evaluate(`document.activeElement?.matches(${JSON.stringify(selector)})`),
            );

        // Every control has an accessible name; every group, list and menu says what it holds.
        const unnamed = await b.evaluate(
            `(()=>{const g=document.querySelector(${jsHook('kit.gallery')});const name=(e)=>(e.getAttribute('aria-label')||e.labels?.[0]?.textContent||e.closest('label')?.textContent||e.textContent||'').trim();return [...g.querySelectorAll('button,input,select,[role=radiogroup],[role=listbox],[role=menu]')].filter((e)=>!name(e)&&!e.getAttribute('aria-labelledby')).map((e)=>e.outerHTML.slice(0,80));})()`,
        );
        check(unnamed.length === 0, `Kit controls without a name: ${JSON.stringify(unnamed)}`);

        // Buttons: a click acts; disabled refuses; loading is busy and inert until it ends.
        await click(hook('kit.button'));
        await log('button: Apply');
        check(await q(hook('kit.button-disabled'), 'e.disabled'), 'A disabled button is disabled');
        await click(hook('kit.button-loading'));
        check(
            await q(hook('kit.button-loading'), "e.disabled&&e.getAttribute('aria-busy')!==null"),
            'A loading button is busy and inert',
        );
        await log('loading: off');
        check(
            await q(hook('kit.button-loading'), '!e.disabled&&!e.hasAttribute("aria-busy")'),
            'Loading ends',
        );
        check(
            await q(
                hook('kit.button-icon'),
                "e.getAttribute('aria-label')==='Find'&&!!e.querySelector('svg')",
            ),
            'An icon-only button is named by its label',
        );
        await click(hook('kit.button-icon'));
        await log('button: Find');

        // Toggles: pressed, and mixed (a selection that is partly so) pressing to on.
        await click(hook('kit.toggle'));
        await log('toggle: true');
        check(
            await q(hook('kit.toggle'), "e.getAttribute('aria-pressed')==='true'"),
            'Toggle pressed',
        );
        check(
            await q(hook('kit.toggle-mixed'), "e.getAttribute('aria-pressed')==='mixed'"),
            'Toggle mixed',
        );
        await click(hook('kit.toggle-mixed'));
        await log('toggle-mixed: true');

        // Segmented: arrows move the choice, one Tab stop, mixed chooses nothing.
        const segment = (selector, value) => `${selector} [data-value="${value}"]`;
        await click(segment(hook('kit.segmented'), 'start'));
        await b.key('ArrowRight');
        await log('segmented: center');
        await focused(segment(hook('kit.segmented'), 'center'));
        await b.key('ArrowLeft');
        await b.key('ArrowLeft');
        await log('segmented: justify');
        check(
            await q(
                hook('kit.segmented'),
                '[...e.children].filter((c)=>c.tabIndex===0).length===1',
            ),
            'A segmented control is one Tab stop',
        );
        check(
            await q(
                hook('kit.segmented-mixed'),
                "e.hasAttribute('data-mixed')&&![...e.children].some((c)=>c.getAttribute('aria-checked')==='true')&&e.children[0].tabIndex===0",
            ),
            'A mixed segmented control chooses nothing and is still reachable',
        );
        await click(segment(hook('kit.segmented-mixed'), 'end'));
        await log('segmented-mixed: end');

        // Text: committed on Enter, Escape restores the committed value.
        const field = (selector) => `${selector} input`;
        await click(field(hook('kit.text')));
        await b.key('a', ['Control']);
        await b.type('Caption');
        await b.key('Enter');
        await log('text: Caption');
        await b.type(' draft');
        await b.key('Escape');
        check(
            await q(hook('kit.text'), "e.querySelector('input').value==='Caption'"),
            'Escape restores',
        );

        // Number: an exact length kept as written, a refusal, stepping by the last term.
        await click(field(hook('kit.number')));
        await b.key('a', ['Control']);
        await b.type('100mm+3pt');
        await b.key('Enter');
        await log('number: 100mm + 3pt');
        await b.key('ArrowUp');
        await log('number: 100mm + 4pt');
        await b.key('ArrowDown', ['Shift']);
        await log('number: 100mm - 6pt');
        await b.key('ArrowUp', ['Shift']);
        await log('number: 100mm + 4pt');
        await b.key('ArrowDown', ['Shift']);
        await log('number: 100mm - 6pt');
        await b.key('a', ['Control']);
        await b.type('wide');
        await b.key('Enter');
        await b.wait(() =>
            q(
                hook('kit.number'),
                "e.hasAttribute('data-error')&&e.querySelector('input').getAttribute('aria-invalid')!==null&&e.querySelector('[id$=message]').textContent==='Not a length: wide'",
            ),
        );
        await b.key('Escape');
        check(
            await q(
                hook('kit.number'),
                "e.querySelector('input').value==='100mm - 6pt'&&!e.hasAttribute('data-error')",
            ),
            'Escape restores the committed length and clears the refusal',
        );

        // States: disabled, mixed, error and loading fields.
        check(
            await q(hook('kit.number-disabled'), "e.querySelector('input').disabled"),
            'Disabled field',
        );
        check(
            await q(
                hook('kit.number-mixed'),
                "e.querySelector('input').placeholder==='Mixed'&&e.querySelector('input').value===''",
            ),
            'A mixed number field is empty and says Mixed',
        );
        check(
            await q(
                hook('kit.select-mixed'),
                "e.querySelector('.kit-dropdown__trigger').textContent==='Mixed'",
            ),
            'Mixed select',
        );
        check(
            await q(
                hook('kit.text-error'),
                "e.querySelector('p:not([hidden])')?.textContent==='An id is one word'",
            ),
            'An error field shows its refusal',
        );
        check(
            await q(hook('kit.text-loading'), "e.getAttribute('aria-busy')!==null"),
            'Loading field',
        );

        // Select and colour.
        await b.evaluate(
            `document.querySelector(${jsHook('kit.select', ' .kit-dropdown__trigger')}).value='screen'`,
        );
        await commitChoice(b, `${hook('kit.select')} .kit-dropdown__trigger`);
        await log('select: screen');
        await click(`${hook('kit.colour')} input:not([type=color])`);
        await b.key('a', ['Control']);
        await b.type('#AA3300');
        await b.key('Enter');
        await log('colour: #aa3300');
        check(
            await q(hook('kit.colour'), "e.querySelector('input[type=color]').value==='#aa3300'"),
            'Picker follows',
        );

        // Checkboxes: mixed checks on a click.
        check(
            await q(hook('kit.checkbox-mixed'), 'e.querySelector("input").indeterminate'),
            'Mixed checkbox',
        );
        await click(`${hook('kit.checkbox-mixed')} input`);
        await log('checkbox-mixed: true');
        await click(`${hook('kit.checkbox')} input`);
        await log('checkbox: false');

        // Sections and provenance: a collapsed section opens; an override resets to inheritance.
        const sectionHead = (selector) => `${selector} > button`;
        check(
            await q(hook('kit.section-collapsed'), 'e.lastElementChild.hidden'),
            'Collapsed section',
        );
        await click(sectionHead(hook('kit.section-collapsed')));
        check(
            await q(
                hook('kit.section-collapsed'),
                "!e.lastElementChild.hidden&&e.firstElementChild.getAttribute('aria-expanded')==='true'",
            ),
            'A section opens',
        );
        check(await q(hook('kit.section'), "e.dataset.overrides==='1'"), 'One override');
        check(
            await q(
                hook('kit.provenance-inherited'),
                "e.dataset.origin==='inherited'&&e.getAttribute('aria-label')==='Font: From style Body'",
            ),
            'Inherited provenance names its style',
        );
        check(
            await q(hook('kit.provenance-default'), "e.dataset.origin==='default'"),
            'Default provenance',
        );
        await click(hook('kit.provenance-overridden'));
        await focused('[role=menu] button:not(:disabled)');
        check(await q(hook('kit.provenance-reset'), '!e.disabled'), 'An override can be reset');
        await click(hook('kit.provenance-reset'));
        await log('reset: Size');
        check(
            (await q(hook('kit.provenance-overridden'), "e.dataset.origin==='inherited'")) &&
                (await q(hook('kit.size'), "e.querySelector('input').value==='10pt'")) &&
                (await q(hook('kit.section'), "e.dataset.overrides==='0'")),
            'Reset returns the value to its style',
        );
        await b.key('Escape');
        await click(hook('kit.provenance-inherited'));
        await b.wait(() => b.evaluate(`!!document.querySelector('[role=menu]:not([hidden])')`));
        check(
            await b.evaluate(
                `[...document.querySelectorAll('[role=menu]:not([hidden]) [role=menuitem]')].at(-1).disabled`,
            ),
            'An inherited value has nothing to reset',
        );
        await b.key('Escape');
        await b.wait(() => b.evaluate(`!document.querySelector('[role=menu]:not([hidden])')`));

        // Panels and lists in their empty, loading and error states.
        check(
            await q(hook('kit.panel-empty'), "e.textContent.includes('No objects on this page')"),
            'Empty panel',
        );
        check(
            await q(hook('kit.panel-loading'), "e.getAttribute('aria-busy')!==null"),
            'Loading panel',
        );
        check(await q(hook('kit.panel-error'), "!!e.querySelector('[role=alert]')"), 'Error panel');
        check(await q(hook('kit.list-empty'), "e.textContent==='No swatches'"), 'Empty list');
        check(
            await q(hook('kit.list-loading'), "e.getAttribute('aria-busy')!==null"),
            'Loading list',
        );
        check(
            await q(hook('kit.list-error'), "e.textContent.includes('could not be read')"),
            'Error list',
        );

        // Dialog: focus moves in, Tab stays inside, Escape closes and returns focus.
        await click(hook('kit.dialog-open'));
        await b.wait(() => q(hook('kit.dialog'), 'e.open'));
        await focused(field(hook('kit.dialog-name')));
        await b.key('Tab', ['Shift']);
        await focused(hook('kit.dialog-close'));
        await b.key('Tab', ['Shift']);
        await focused(hook('kit.dialog-ok'));
        await b.key('Tab');
        await focused(hook('kit.dialog-close'));
        await b.key('Escape');
        await b.wait(() => q(hook('kit.dialog'), '!e.open'));
        await log('dialog closed');
        await focused(hook('kit.dialog-open'));
        await click(hook('kit.dialog-open'));
        await b.wait(() => q(hook('kit.dialog'), 'e.open'));
        await b.key('a', ['Control']);
        await b.type('Lower Reach');
        await click(hook('kit.dialog-ok'));
        await log('dialog closed');
        check(await q(hook('kit.dialog'), '!e.open'), 'The primary action closes the dialog');

        // Menu button: opens on its first item, arrows skip disabled items, Enter chooses.
        await click(hook('kit.menu'));
        await focused(hook('kit.menu-front'));
        await b.key('ArrowDown');
        await focused(hook('kit.menu-back'));
        await b.key('ArrowDown');
        await focused(hook('kit.menu-snap'));
        await b.key('Enter');
        await log('menu: snap false');
        await focused(hook('kit.menu'));
        check(
            await q(
                hook('kit.menu'),
                "document.getElementById(e.getAttribute('aria-controls')).hidden",
            ),
            'Choosing closes the menu',
        );
        await b.key('ArrowDown');
        await focused(hook('kit.menu-front'));
        await b.key('End');
        await focused(hook('kit.menu-snap'));
        await b.key('Escape');
        await focused(hook('kit.menu'));
        check(
            await q(
                hook('kit.menu'),
                "document.getElementById(e.getAttribute('aria-controls')).hidden&&e.getAttribute('aria-expanded')==='false'",
            ),
            'Escape closes the menu',
        );

        // Context menu from the keyboard.
        await click(hook('kit.context-target'));
        await b.key('F10', ['Shift']);
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('kit.context-menu')})`));
        await focused(hook('kit.context-duplicate'));
        await b.key('ArrowDown');
        await b.key('Enter');
        await log('context: delete');
        check(
            await b.evaluate(`!document.querySelector(${jsHook('kit.context-menu')})`),
            'Choosing closes the context menu',
        );
        await focused(hook('kit.context-target'));

        // Tooltip after hovering; leaving hides it.
        const box = await q(
            hook('kit.tooltip-target'),
            '(()=>{const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()',
        );
        await b.move(box.x, box.y);
        await b.wait(() =>
            b.evaluate(
                `document.querySelector('[role=tooltip]')?.textContent==='Fit the frame to its text'`,
            ),
        );
        check(
            await q(
                hook('kit.tooltip-target'),
                "document.getElementById(e.getAttribute('aria-describedby'))?.getAttribute('role')==='tooltip'",
            ),
            'The tooltip describes its control',
        );
        await b.move(4, 4);
        await b.wait(() => b.evaluate(`!document.querySelector('[role=tooltip]')`));

        // List: click selects, arrows and End move, Enter opens.
        await click(hookKey('kit.row', '2'));
        await log('list: 2');
        await b.key('ArrowDown');
        await log('list: 3');
        await b.key('End');
        await log('list: 4');
        await b.key('Enter');
        await log('list open: 4');
        check(
            await b.evaluate(
                `document.querySelector(${jsHookKey('kit.row', '4')}).getAttribute('aria-selected')==='true'`,
            ),
            'The opened row is selected',
        );

        // The workspace controls. Scrub: dragging the label right steps the value up, once.
        const label = await q(
            `${hook('kit.scrub')} label`,
            "(()=>{e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect();return{x:r.x+r.width/2,y:r.y+r.height/2};})()",
        );
        await b.drag(label, { x: label.x + 20, y: label.y });
        await log('scrub: 5');
        // Switch: a click turns it off; a mixed switch turns on.
        await click(hook('kit.switch'));
        await log('switch: false');
        await click(hook('kit.switch-mixed'));
        await log('switch-mixed: true');
        // Tabs: a click and the arrows choose a tab and show its panel.
        await click(hook('kit.tab-history'));
        await log('tabs: history');
        await b.key('ArrowLeft');
        await log('tabs: problems');
        check(
            await q(hook('kit.tab-problems'), "e.getAttribute('aria-selected')==='true'"),
            'The chosen tab is selected',
        );
        // Tree: arrows move, Right opens and enters, Enter opens a row.
        await click(hookKey('kit.tree-row', 'page'));
        await log('tree: page');
        await b.key('ArrowRight');
        await b.key('ArrowRight');
        await log('tree: title');
        await b.key('ArrowDown');
        await log('tree: group');
        await b.key('Enter');
        await log('tree open: group');
        // Formatting controls. An icon group presses each button on its own.
        await click(`${hook('kit.icon-group')} [data-value="strong"]`);
        await log('character: strong true');
        check(
            await q(
                `${hook('kit.icon-group')} [data-value="strong"]`,
                "e.getAttribute('aria-pressed')==='true'",
            ),
            'A pressed icon stays pressed',
        );
        // A colour well opens its swatches on the current one; a click chooses and closes it.
        await click(`${hook('kit.colour-well')} button`);
        await focused(`${hook('kit.colour-well')} [aria-pressed="true"]`);
        await click(`${hook('kit.colour-well')} [aria-label="Warm"]`);
        await log('fill: Warm');
        check(
            await q(`${hook('kit.colour-well')} [role=dialog]`, 'e.hidden'),
            'Choosing closes the well',
        );
        await click(`${hook('kit.colour-well')} button`);
        await b.key('Escape');
        await focused(`${hook('kit.colour-well')} > button`);
        // A section's Enabled switch turns its effect on.
        await click(hook('kit.section-enabled'));
        await log('drop cap: true');
        // A field with a preview previews each step and commits once, on Enter.
        await click(`${hook('kit.number-preview')} input`);
        await b.key('ArrowUp');
        await log('lines preview: 4');
        await b.key('Enter');
        await log('lines: 4');
        // An inherited field shows the value in force and steps from it.
        check(
            await q(
                `${hook('kit.number-inherited')} input`,
                "e.value===''&&e.placeholder==='11pt'",
            ),
            'An inherited field shows the value in force',
        );
        // Status: the problems item opens its detail; Escape closes it.
        await click(hook('kit.status-problems'));
        await log('status: problems');
        check(await q(hook('kit.status-detail'), '!e.hidden'), 'The status detail opens');
        await b.key('Escape');
        check(await q(hook('kit.status-detail'), 'e.hidden'), 'Escape closes the status detail');
        // Toast: shown above the status bar with one action, which runs and dismisses it.
        await click(hook('kit.toast-show'));
        await b.wait(() => b.evaluate(`!!document.querySelector(${jsHook('kit.toast')})`));
        await click(hook('kit.toast-action'));
        await log('toast: open');
        check(
            await b.evaluate(`!document.querySelector(${jsHook('kit.toast')})`),
            'The toast leaves after its action',
        );

        // Themes: dark redefines the tokens; light restores them.
        const surface = () =>
            b.evaluate(
                `getComputedStyle(document.querySelector(${jsHook('kit.panel')})).backgroundColor`,
            );
        // System follows the browser's preference, which may be either: choose Light first.
        await click(`${hook('kit.theme')} [data-value="light"]`);
        await log('theme: light');
        const light = await surface();
        if (shots) {
            await fs.mkdir(shots, { recursive: true });
            await b.evaluate('document.activeElement?.blur?.()');
            await b.screenshot(path.join(shots, `${tag}-kit-light.png`));
        }
        await click(`${hook('kit.theme')} [data-value="dark"]`);
        await log('theme: dark');
        const dark = await surface();
        check(dark !== light, `The dark theme repaints surfaces (${light} / ${dark})`);
        if (shots) {
            await b.evaluate('document.activeElement?.blur?.()');
            await b.screenshot(path.join(shots, `${tag}-kit-dark.png`));
        }
        await click(`${hook('kit.theme')} [data-value="light"]`);
        check((await surface()) === light, 'Light restores the surfaces');
        const prefersDark = await b.evaluate("matchMedia('(prefers-color-scheme: dark)').matches");
        await click(`${hook('kit.theme')} [data-value="system"]`);
        await log('theme: system');
        check(
            (await surface()) === (prefersDark ? dark : light),
            'System follows the browser preference',
        );
        check(!b.errors.length, JSON.stringify(b.errors));
    });
    console.log(JSON.stringify({ kit: 'pass', browser: tag }));
} finally {
    await app.close();
}
