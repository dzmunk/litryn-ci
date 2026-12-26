// The link a caret or selection stands in (`\link(target){body}`), read from the source as
// written, and the edits that write one, change its target or take it away keeping its text.
import { refusal } from '../messages/say.ts';
import type { Change } from './changes.ts';
import { quoted, unquoted } from './string_literal.ts';
import { unwrapChanges } from './unwrap.ts';
import { checkRange, label } from './vocabulary_source.ts';
import { around, entries } from './written.ts';

/** Refuses a selection a link cannot hold: text across lines or holding commands. A caret holds
 * one, whose link shows its address. */
export function linkableRange(source: string, from: number, to: number) {
    checkRange(source, from, to);
    if (/[\\{}\r\n]/.test(source.slice(from, to))) throw refusal('edits.link-plain');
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

/** The innermost `\link` whose body holds `from`–`to`: its command and the one round it, its options,
 * where its target is written and `target` as it reads, an address unquoted or an id; null when
 * none does. */
export function linkAt(source: string, from: number, to: number) {
    const round = around(source, from, to);
    const k = round.findLastIndex((c) => c.name === 'link');
    const call = round[k];
    if (!call) return null;
    const options = entries(source, call.open, call.close);
    const written = options.find((o) => !o.name || o.name === 'target');
    const text = written ? source.slice(written.value, written.to) : '';
    const exact = /^\[(=*)\[([^]*)\]\1\]$/.exec(text);
    const target = unquoted(text) ?? exact?.[2] ?? text;
    return { call, parent: round[k - 1], options, written, target };
}

const needLink = (source: string, from: number, to: number) => {
    const link = linkAt(source, from, to);
    if (!link) throw refusal('edits.link-none');
    return link;
};

/** The link taken away, its text kept and reading as it did. */
export function unlinkChanges(source: string, from: number, to: number) {
    const { call, parent } = needLink(source, from, to);
    return unwrapChanges(source, call, parent);
}

/** The link's target changed to `target`, and nothing else of the link. */
export function relinkChanges(source: string, from: number, to: number, target: string): Change[] {
    const { call, options, written } = needLink(source, from, to);
    const value = linkTarget(target);
    if (written) return [{ from: written.value, to: written.to, insert: value }];
    if (call.open < 0) {
        const end = call.from + '\\link'.length;
        return [{ from: end, to: end, insert: `(${value})` }];
    }
    const at = call.open + 1;
    return [{ from: at, to: at, insert: options.length ? `${value}, ` : value }];
}
