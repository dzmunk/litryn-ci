// Diagnostic only. OS keys drive stock Anthy; these controls own no Litryn source.
// Observed values/selection/EC buffers are evidence, never a mutation protocol.
export async function chromeSurfaceMatrix({
    call,
    evaluate,
    keys,
    focus,
    originalEngine,
    pause,
    result,
}) {
    const title = await evaluate('document.title');
    const surfaces = ['textarea', 'input', 'plaintext', 'editcontext'];
    const cases = [
        'commit',
        'cancel',
        'empty',
        'selection-commit',
        'selection-cancel',
        'blur',
        'retire',
        'repeat-commit',
        'repeat-cancel',
    ];
    result.surfaces = [];
    for (const surface of surfaces) {
        const available = await evaluate(`typeof EditContext==='function'`);
        if (surface === 'editcontext' && !available) {
            result.surfaces.push({ surface, status: 'UNAVAILABLE' });
            continue;
        }
        for (const name of cases) {
            console.log('Surface', surface, name);
            const marker = surface + '/' + name;
            await call('Page.navigate', {
                url:
                    'data:text/html;charset=utf-8,' +
                    encodeURIComponent(
                        '<title>' + title + '</title><p id="ready">' + marker + '</p>',
                    ),
            });
            let loaded = false;
            for (let i = 0; i < 100; i++) {
                if (
                    await evaluate(
                        `document.getElementById('ready')?.textContent===${JSON.stringify(marker)}`,
                    )
                ) {
                    loaded = true;
                    break;
                }
                await pause(20);
            }
            if (!loaded) throw Error('Diagnostic page did not load');
            const initial = name.startsWith('selection-') ? 'ABCD' : '';
            await evaluate(`(()=>{
                window.probeListeners?.abort();window.probeListeners=new AbortController();
                window.serial??=0;window.started??=performance.now();window.trace=[];window.overflow=false;
                document.body.innerHTML=${JSON.stringify(surface === 'textarea' ? '<textarea id="sink"></textarea>' : surface === 'input' ? '<input id="sink" type="text">' : surface === 'plaintext' ? '<div id="sink" contenteditable="plaintext-only"></div>' : '<div id="sink" tabindex="0" role="textbox" aria-label="Diagnostic EditContext"></div>')}+'<button id="outside">Other focus</button>';
                const s=document.getElementById('sink');s.style.cssText='display:block;width:800px;height:350px;font:32px monospace;border:2px solid black';
                window.ec=null;
                const value=${JSON.stringify(initial)};
                if(${JSON.stringify(surface)}==='editcontext'){
                    window.ec=new EditContext({text:value,selectionStart:value?1:0,selectionEnd:value?3:0});s.editContext=ec;
                    ec.updateControlBounds(s.getBoundingClientRect());ec.updateSelectionBounds(new DOMRect(20,30,1,40));
                }else if('value' in s){s.value=value;s.setSelectionRange(value?1:0,value?3:0);}
                else{s.textContent=value;const r=document.createRange();if(value){r.setStart(s.firstChild,1);r.setEnd(s.firstChild,3);}else r.selectNodeContents(s);getSelection().removeAllRanges();getSelection().addRange(r);}
                const field=x=>typeof x==='string'?x.slice(0,80):x??null;
                window.probeState=()=>({value:field(ec?ec.text:('value'in s?s.value:s.textContent)),selection:ec?[ec.selectionStart,ec.selectionEnd]:('selectionStart'in s?[s.selectionStart,s.selectionEnd]:[getSelection()?.anchorOffset,getSelection()?.focusOffset]),focus:document.activeElement?.id,documentFocused:document.hasFocus()});
                const record=(e,phase)=>{
                    if(trace.length>=512){overflow=true;return;}
                    trace.push({order:serial++,ms:Math.round(performance.now()-started),phase,type:e.type,target:e.target===ec?'EditContext':e.target.tagName,role:e.target.getAttribute?.('role')??null,
                        isTrusted:e.isTrusted,cancelable:e.cancelable,defaultPrevented:e.defaultPrevented,inputType:e.inputType??null,isComposing:e.isComposing??null,
                        data:field(e.data),text:field(e.text),key:field(e.key),code:field(e.code),updateRangeStart:e.updateRangeStart??null,updateRangeEnd:e.updateRangeEnd??null,
                        selectionStart:e.selectionStart??null,selectionEnd:e.selectionEnd??null,formats:e.getTextFormats?.().map(f=>({start:f.rangeStart,end:f.rangeEnd,style:f.underlineStyle,thickness:f.underlineThickness}))??null,...probeState()});
                };
                const types=['compositionstart','compositionupdate','compositionend','beforeinput','input','textInput','keydown','keyup','blur','focus'];
                for(const capture of [true,false])for(const type of types)document.addEventListener(type,e=>record(e,capture?'capture':'bubble'),{capture,signal:probeListeners.signal});
                if(ec)for(const type of ['textupdate','textformatupdate','characterboundsupdate','compositionstart','compositionend'])ec.addEventListener(type,e=>record(e,'EditContext'),{signal:probeListeners.signal});
                s.focus();window.surfaceFeature={editContext:!!ec,contentEditable:s.contentEditable};
            })()`);
            await focus();
            await evaluate(`(()=>{const s=document.getElementById('sink');s.focus();
                if(${JSON.stringify(initial)}){
                    if(ec)ec.updateSelection(1,3);
                    else if('selectionStart'in s)s.setSelectionRange(1,3);
                    else{const r=document.createRange();r.setStart(s.firstChild,1);r.setEnd(s.firstChild,3);getSelection().removeAllRanges();getSelection().addRange(r);}
                }
            })()`);
            const begin = await evaluate('({feature:surfaceFeature,...probeState()})');
            keys('anthy', 'n', 'i', 'h', 'o', 'n', 'BackSpace', 'n', 'space');
            const preedit = await evaluate('probeState()');
            if (name.includes('cancel')) keys('anthy', 'Escape', 'Escape');
            else if (name === 'empty')
                keys('anthy', 'Escape', 'BackSpace', 'BackSpace', 'BackSpace');
            else if (name === 'blur') {
                await call('Input.dispatchMouseEvent', {
                    type: 'mousePressed',
                    x: 35,
                    y: 390,
                    button: 'left',
                    clickCount: 1,
                });
                await call('Input.dispatchMouseEvent', {
                    type: 'mouseReleased',
                    x: 35,
                    y: 390,
                    button: 'left',
                    clickCount: 1,
                });
            } else if (name === 'retire')
                await evaluate('document.getElementById("sink").remove()');
            else keys('anthy', 'Return');
            await pause(100);
            const terminal = await evaluate('({events:trace.slice(),overflow,...probeState()})');
            if (name.startsWith('repeat-')) {
                keys('anthy', 'n', 'i', 'h', 'o', 'n', 'space', 'Return');
                await pause(100);
            }
            // A later literal is an independent observation, never a terminal heuristic.
            if (!['blur', 'retire'].includes(name)) keys(originalEngine, 'x');
            const continuation = await evaluate(
                '({events:trace.slice(),overflow,...probeState()})',
            );
            if (
                ['commit', 'selection-commit', 'repeat-commit'].includes(name) &&
                terminal.value !== (initial ? 'A日本D' : '日本')
            )
                throw Error(
                    'Commit default action mismatch ' +
                        surface +
                        '/' +
                        name +
                        ': ' +
                        terminal.value,
                );
            if (
                ['cancel', 'empty', 'selection-cancel', 'repeat-cancel'].includes(name) &&
                terminal.value !== (initial ? 'AD' : '')
            )
                throw Error(
                    'Cancellation default action mismatch ' +
                        surface +
                        '/' +
                        name +
                        ': ' +
                        terminal.value,
                );
            result.surfaces.push({ surface, name, begin, preedit, terminal, continuation });
            if (terminal.overflow || continuation.overflow)
                throw Error('Surface trace bound exceeded');
            if (!terminal.events.some((e) => e.type === 'compositionstart' && e.isTrusted))
                throw Error('OS composition did not reach ' + surface + '/' + name);
        }
    }
    // A changed surface is not admission. Commit/cancellation truth table review is required.
    result.status = 'BLOCKED: surface diagnostics require a proved trusted terminal protocol';
}
