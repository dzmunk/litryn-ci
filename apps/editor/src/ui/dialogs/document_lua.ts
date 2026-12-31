// What File › Dependencies says of the document's Lua (SCRIPTING "Trust"): the files that hold it,
// whether it runs, what trusting it covers and what ends that.
import { say } from '../../messages/say';
import { make } from '../kit/dom';

const listed = new Intl.ListFormat('en-GB');

/** Says so in the kit notice `shown`, before its button, while a file of the session holds Lua;
 * `open` is the document's own name. */
export function showDocumentLua(
    shown: HTMLElement,
    { trustRequired, luaFiles = [] }: { trustRequired: boolean; luaFiles?: string[] },
    open: string,
) {
    shown.hidden = !luaFiles.length;
    shown.dataset.tone = trustRequired ? 'warning' : '';
    const files = listed.format(luaFiles.map((path) => path || open));
    shown.firstElementChild!.replaceChildren(
        make(
            'p',
            '',
            say(trustRequired ? 'dependencies.lua-waits' : 'dependencies.lua-runs', { files }),
        ),
        make('p', '', say('dependencies.lua-grant')),
        make('p', '', say('dependencies.lua-reach')),
    );
}
