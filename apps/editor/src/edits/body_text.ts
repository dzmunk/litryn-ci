// Body Text (Word's Normal): the heading or quote holding the caret made ordinary paragraphs,
// its text kept as written, in one edit.
import { refusal } from '../messages/say.ts';
import { mapped, parted } from './changes.ts';
import { unwrapChanges } from './unwrap.ts';
import { around, entries } from './written.ts';

/** The innermost `\heading` or `\quote` whose body holds `from`–`to` written as its body alone, in
 * paragraphs of its own as it was, the caret kept among the same words. One named by an id
 * (`\heading(intro)`, or `id:` anywhere among its options) is refused: references may use the
 * name. */
export function bodyTextChanges(source: string, from: number, to: number) {
    const round = around(source, from, to);
    const k = round.findLastIndex((c) => c.name === 'heading' || c.name === 'quote');
    const call = round[k];
    if (!call) throw refusal('edits.body-text-none');
    const id = entries(source, call.open, call.close).find((o) => !o.name || o.name === 'id');
    if (id) throw refusal('edits.body-text-id', { id: source.slice(id.value, id.to) });
    const owner = round[k - 1];
    const body = { from: owner?.bodyFrom ?? 0, to: owner?.bodyTo ?? source.length };
    // The line ends go in before the spaces its line starts with.
    const start = call.from - /[ \t]*$/.exec(source.slice(body.from, call.from))![0].length;
    const { before, after } = parted(source, body, start, call.to);
    const changes = [
        { from: start, to: start, insert: before },
        ...unwrapChanges(source, call, owner, { starts: !!before, ends: !!after }),
        { from: call.to, to: call.to, insert: after },
    ].filter((c) => c.insert || c.to > c.from);
    return { changes, caret: mapped(changes, from) };
}
