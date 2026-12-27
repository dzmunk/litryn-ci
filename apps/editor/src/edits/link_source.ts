// The edits of the link the caret or the words selected stand in, as their reading tells it
// (`LinkReading`): its target changed, or the link taken away and its text kept; and a link written.
import type { LinkReading } from '../protocol.ts';
import { refusal } from '../messages/say.ts';
import { quoted, unquoted } from './string_literal.ts';
import { unwrapChanges } from './unwrap.ts';
import { checkRange, label } from './vocabulary_source.ts';
import { around, commandAt } from './written.ts';

/** Refuses a selection a link cannot hold: text across lines or holding commands, and words of
 * several of a row's cells, which it would make one. A caret holds one, whose link shows its
 * address. */
export function linkableRange(source: string, from: number, to: number) {
    checkRange(source, from, to);
    const text = source.slice(from, to);
    if (/[\\{}\r\n]/.test(text)) throw refusal('edits.link-plain');
    if (text.includes('|') && around(source, from, to).at(-1)?.name === 'row')
        throw refusal('edits.link-cells');
}

/** A link's target as it is written: an id (a letter, then letters, digits and hyphens) as a name,
 * an address in quotes. */
function linkTarget(target: string) {
    if (!target || /[\u0000-\u001f]/.test(target)) throw refusal('edits.link-target');
    return label.test(target) ? target : quoted(target);
}

/**
 * Selected plain text on one line becomes the body of a link: to an address, or to an id (a
 * heading, figure, table, equation, page, frame, story or paginate) given as a bare name. At a
 * caret the link's text is its address, as Word inserts it, kept exactly as a literal body where
 * it holds what text would read as commands.
 */
export function linkChanges(source: string, from: number, to: number, url: string) {
    linkableRange(source, from, to);
    const target = linkTarget(url);
    const selected = source.slice(from, to);
    if (!selected && /[\\{}]/.test(url) && url.includes(']]')) throw refusal('edits.link-plain');
    const body = selected ? `{${selected}}` : /[\\{}]/.test(url) ? `[[${url}]]` : `{${url}}`;
    return [{ from, to, insert: `\\link(${target})${body}` }];
}

/** A target as a person reads it: an address without its quotes, or an id. */
export function linkedTo({ target }: LinkReading) {
    const written = target ?? '';
    return unquoted(written) ?? /^\[(=*)\[([^]*)\]\1\]$/.exec(written)?.[2] ?? written;
}

/** The link's target changed to `target`, and nothing else of the link. */
export function relinkChanges({ value: [from, to] }: LinkReading, target: string) {
    return [{ from, to, insert: linkTarget(target) }];
}

/** The link taken away, its text kept and reading as it did. */
export function unlinkChanges(source: string, { call: [at] }: LinkReading) {
    const call = commandAt(source, at);
    if (!call) throw refusal('edits.link-none');
    return unwrapChanges(source, call, around(source, at).at(-1));
}
