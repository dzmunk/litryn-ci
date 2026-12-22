// Decrease and Increase level on the item that holds the caret, as a word processor's list
// buttons do (LANGUAGE "Lists": a list in an item nests, its depth its `level`). Increase puts the
// item in a list inside the item above it, joining one that ends that item; Decrease takes it out
// to follow the item its list is in, the items after it in its list going with it as its own
// nested list, so their order on the page never changes. Each is one edit of the item's bytes,
// moved exactly; an item holding literal text (`[[…]]`, `\verb`), whose braces need not pair, is
// refused rather than guessed at.
import { refusal } from '../messages/say.ts';
import { enclosingHeader } from './heading_source';

const HEADER = /\\(item|list)(?![A-Za-z0-9-])(\([^(){}\r\n]*\))?\{/y;

/** The element whose `\` is at `at`: its name, its options as written ('' without), where its body
 * opens and where its closing brace is; null if no `\item` or `\list` header stands there or its
 * braces do not pair. */
function element(source: string, at: number) {
    HEADER.lastIndex = at;
    const found = HEADER.exec(source);
    if (!found) return null;
    const open = at + found[0].length - 1;
    let depth = 0;
    for (let i = open; i < source.length; ++i) {
        const c = source[i];
        if ((c !== '{' && c !== '}') || source[i - 1] === '\\') continue;
        if (c === '{') ++depth;
        else if (--depth === 0)
            return { name: found[1]!, options: found[2] ?? '', start: at, open, close: i };
    }
    return null;
}
type Element = NonNullable<ReturnType<typeof element>>;

/** The `\item`s written directly in a list's body, in order. */
function items(source: string, list: Element) {
    const found: Element[] = [];
    let at = list.open + 1;
    while (at < list.close) {
        while (at < list.close && /\s/.test(source[at]!)) ++at;
        if (at >= list.close) break;
        const item = element(source, at);
        if (!item || item.name !== 'item') return null;
        found.push(item);
        at = item.close + 1;
    }
    return found;
}

/** The item holding `from` to `to` and the list it is written in, or why there is none. */
function itemAt(source: string, from: number, to: number) {
    const start = enclosingHeader(source, from, ['item']);
    const item = start < 0 ? null : element(source, start);
    if (!item || to > item.close) throw refusal('edits.level-needs-item');
    const text = source.slice(item.start, item.close + 1);
    if (text.includes('[[') || /\\verb(?:atim)?(?![A-Za-z0-9-])/.test(text))
        throw refusal('edits.level-literal');
    const listStart = enclosingHeader(source, item.start, ['list', 'item']);
    const list = listStart < 0 ? null : element(source, listStart);
    if (!list || list.name !== 'list') throw refusal('edits.level-needs-item');
    const siblings = items(source, list);
    const index = siblings?.findIndex((s) => s.start === item.start) ?? -1;
    if (!siblings || index < 0) throw refusal('edits.level-needs-item');
    return { item, list, siblings, index };
}

/** The list that ends `item`'s body, written last in it, or null. */
function endingList(source: string, item: Element) {
    let end = item.close - 1;
    while (end > item.open && /\s/.test(source[end]!)) --end;
    if (source[end] !== '}') return null;
    const start = enclosingHeader(source, end, ['list']);
    const list = start < 0 ? null : element(source, start);
    return list && list.close === end && start > item.open ? list : null;
}

/** The nested list's own options: its kind, so a numbered list nests a numbered one. */
const kindOf = (options: string) => {
    const kind = /(?:^\(|,)\s*kind:\s*([a-z-]+)\s*(?:,|\)$)/.exec(options)?.[1];
    return kind ? `(kind: ${kind})` : '';
};

/** Increase level: the item goes into the item above it, at the end of the list ending it or in
 * a new one of its list's kind. The caret keeps its place in the item's text. */
export function increaseLevelChanges(source: string, from: number, to: number) {
    const { item, list, siblings, index } = itemAt(source, from, to);
    if (index === 0) throw refusal('edits.level-first-item');
    const above = siblings[index - 1]!;
    const text = source.slice(item.start, item.close + 1);
    const removal = { from: above.close + 1, to: item.close + 1, insert: '' };
    const nested = endingList(source, above);
    const at = nested ? nested.close : above.close;
    const before = nested ? '\n' : `\n\\list${kindOf(list.options)}{`;
    const insert = before + text + (nested ? '' : '}');
    return {
        changes: [{ from: at, to: at, insert }, removal],
        caret: at + before.length + (from - item.start),
    };
}

/** Decrease level: the item comes out of its list to follow the item that list is in; the items
 * after it in that list stay after it, as its own nested list. */
export function decreaseLevelChanges(source: string, from: number, to: number) {
    const { item, list, siblings, index } = itemAt(source, from, to);
    const ownerStart = enclosingHeader(source, list.start, ['list', 'item']);
    const owner = ownerStart < 0 ? null : element(source, ownerStart);
    if (!owner || owner.name !== 'item') throw refusal('edits.level-outermost');
    const after = siblings.slice(index + 1);
    const rest = after.length
        ? `\n\\list${list.options}{\n${source.slice(after[0]!.start, after.at(-1)!.close + 1)}\n}`
        : '';
    const moved = source.slice(item.start, item.close) + rest + '}';
    // Before the item, back over the spaces that set it apart; with nothing before it, the
    // whole list goes, with the spaces before it.
    const back = (at: number) => {
        while (at > 0 && /\s/.test(source[at - 1]!)) --at;
        return at;
    };
    const removal =
        index === 0
            ? { from: back(list.start), to: list.close + 1, insert: '' }
            : { from: back(item.start), to: list.close, insert: '' };
    const at = owner.close + 1;
    const removed = removal.to - removal.from;
    return {
        changes: [removal, { from: at, to: at, insert: '\n' + moved }],
        caret: at - removed + 1 + (from - item.start),
    };
}
