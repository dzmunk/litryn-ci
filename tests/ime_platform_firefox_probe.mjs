// Bare textarea platform contract. No Litryn adapter or native document is loaded.
import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import { withFirefoxIme, pause } from './ime_platform_driver.mjs';
const evidence = process.argv[2];
if (!evidence) throw Error('usage: node tests/ime_platform_firefox_probe.mjs EVIDENCE.json');
const result = { status: 'UNRUN', histories: [] };
try {
    await withFirefoxIme(async (browser) => {
        result.platform = browser.platform;
        const html = `<!doctype html><textarea style="margin:100px;width:600px;height:150px"></textarea><script>
   window.trace=[];const sink=document.querySelector('textarea');
   for(const type of ['keydown','compositionstart','compositionupdate','compositionend','beforeinput','input'])
    document.addEventListener(type,e=>{if(trace.length<256)trace.push({type:e.type,trusted:e.isTrusted,
     composing:e.isComposing??null,inputType:e.inputType??null,data:e.data??null,key:e.key??null,
     cancelable:e.cancelable,focused:document.activeElement===sink,start:sink.selectionStart,
     end:sink.selectionEnd,value:sink.value});},true);
   <\/script>`;
        for (const kind of ['commit', 'escape', 'empty']) {
            await browser.navigate('data:text/html;charset=utf-8,' + encodeURIComponent(html));
            await browser.focus();
            await browser.click({ x: 200, y: 170 });
            await browser.keys('anthy', 'n', 'i', 'h', 'o', 'n', 'space');
            const preedit = await browser.evaluate(
                '({events:trace,value:document.querySelector("textarea").value})',
            );
            assert(preedit.events.some((e) => e.type === 'compositionstart' && e.trusted));
            assert(preedit.events.some((e) => e.type === 'input' && e.trusted && e.composing));
            if (kind === 'commit') await browser.keys('anthy', 'Return');
            else if (kind === 'escape') await browser.keys('anthy', 'Escape', 'Escape');
            else await browser.keys('anthy', 'Escape', 'BackSpace', 'BackSpace', 'BackSpace');
            await pause(100);
            const terminal = await browser.evaluate(
                '({events:trace,value:document.querySelector("textarea").value})',
            );
            result.pending = { kind, terminal };
            const end = terminal.events.findIndex((e) => e.type === 'compositionend');
            assert(end >= 0);
            assert.equal(terminal.events[end].trusted, true);
            const final = terminal.events
                .slice(end + 1)
                .find((e) => e.type === 'input' && !e.composing);
            assert(final?.trusted);
            assert.equal(final.inputType, 'insertCompositionText');
            assert.equal(final.data, kind === 'commit' ? '日本' : '');
            assert.equal(terminal.value, kind === 'commit' ? '日本' : '');
            browser.engine(browser.originalEngine);
            await browser.type('x');
            const value = await browser.evaluate('document.querySelector("textarea").value');
            assert.equal(value, terminal.value + 'x');
            result.histories.push({
                kind,
                preedit: preedit.value,
                terminal,
                value,
                events: await browser.evaluate('trace'),
            });
        }
    });
    delete result.pending;
    result.status =
        'PASS: bare Firefox/Anthy trusted commit, Escape/empty cancellation and independent typing';
} catch (error) {
    result.status = 'FAIL: ' + error.message;
    process.exitCode = 1;
    console.error(error);
}
await fs.writeFile(evidence, JSON.stringify(result, null, 2) + '\n');
console.log(result.status);
