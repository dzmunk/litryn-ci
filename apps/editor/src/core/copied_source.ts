// Copied source (EDITING "Copied source") in the browser: the clipboard holds a selection's text as
// any copy does, and beside it, as HTML of the same text, one element whose data-litryn attribute
// carries its source. The page's paste reads that attribute alone (app/native_input.js); the
// session decides what of it the document takes.
import { refusal, say } from '../messages/say';
import type { MessageKey } from '../messages/say';
import type { Snapshot } from '../protocol';
import type { PASTE_REASONS } from '../../host/protocol_constants.mjs';
import { problemText } from './problem_names';

/** The text as HTML, a line break at each of its lines' ends, with its source. */
function withSource(text: string, source: string) {
    const element = document.createElement('span');
    element.setAttribute('data-litryn', source);
    text.split('\n').forEach((line, i) => {
        if (i) element.append(document.createElement('br'));
        element.append(line);
    });
    return element.outerHTML;
}

/** Puts `text` on the clipboard, its source beside it where the browser takes both; the text alone
 * as ever where it does not, or refuses. */
export async function writeClipboard(text: string, source: string) {
    if (source && typeof ClipboardItem === 'function' && navigator.clipboard.write) {
        const blob = (type: string, value: string) => ({ [type]: new Blob([value], { type }) });
        try {
            return await navigator.clipboard.write([
                new ClipboardItem({
                    ...blob('text/plain', text),
                    ...blob('text/html', withSource(text, source)),
                }),
            ]);
        } catch (error) {
            if (!text) throw error;
        }
    }
    // An object alone has no text to write in its place.
    if (!text) throw refusal('input.copy-failed');
    await navigator.clipboard.writeText(text);
}

const WHY = {
    limit: 'input.paste-limit',
    damaged: 'input.paste-damaged',
    declaration: 'input.paste-declaration',
    lua: 'input.paste-lua',
    file: 'input.paste-file',
    command: 'input.paste-command',
    target: 'input.paste-target',
    address: 'input.paste-address',
    place: 'input.paste-place',
    problem: 'input.paste-problem',
} as const satisfies Record<Exclude<(typeof PASTE_REASONS)[number], null>, MessageKey>;

/** Why a paste brought its text alone, or nothing where it had none: what of its source this
 * document does not take. */
export async function pastedPlain(paste: NonNullable<Snapshot['paste']>, text: string) {
    const line = paste.name.replace(/\s+/g, ' ');
    const name = line.length > 40 ? `${line.slice(0, 40).toWellFormed()}…` : line;
    const problem = paste.problem === null ? '' : await problemText(paste.problem);
    // The placeholders a reason does not name stay unread.
    const why = say(WHY[paste.reason as keyof typeof WHY] as 'input.paste-problem', {
        name,
        problem,
    }).replace(/\.$/, '');
    return say(text ? 'input.pasted-plain' : 'input.pasted-nothing', { why });
}
