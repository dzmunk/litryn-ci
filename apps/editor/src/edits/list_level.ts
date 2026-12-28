// Decrease and Increase level on the item that holds the caret, as a word processor's list
// buttons do (LANGUAGE "Lists": a list in an item nests, its depth its `level`). Increase puts the
// item in a list inside the item above it, joining one that ends that item; Decrease takes it out
// to follow the item its list is in, the items after it in its list going with it as its own
// nested list, so their order on the page never changes. Each is one edit of the item's bytes, its
// lines indented for its new depth, a nested list on lines of its own (EDITING "Written source");
// an item holding literal text (`[[…]]`, `\verb`), whose braces need not pair, is refused rather
// than guessed at.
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

/** The spaces and line endings before `at`: where they start. */
const back = (source: string, at: number) => {
    while (at > 0 && /\s/.test(source[at - 1]!)) --at;
    return at;
};
/** The spaces and line endings that set `item` apart from what stands before it in its list: one
 * put beside it stands as it does. */
const apart = (source: string, item: Element) => source.slice(back(source, item.start), item.start);
/** The indentation of the line `at` stands on. */
const indentOf = (source: string, at: number) =>
    /^[ \t]*/.exec(source.slice(source.lastIndexOf('\n', at - 1) + 1, at))![0];

/** `text`, the item written at the indentation `was`, as it stands at `now`: its further lines
 * moved with it where each stands at `was` or deeper, else its bytes as they are; and where the
 * place `caret` characters into it then is. */
function movedTo(text: string, was: string, now: string, caret: number) {
    const lines = text.split('\n');
    const moves = lines.slice(1).every((line) => !line.trim() || line.startsWith(was));
    if (!moves) return { text, caret };
    let at = lines[0]!.length + 1,
        moved = caret;
    const out = lines.map((line, i) => {
        if (!i || !line.trim()) {
            at += i ? line.length + 1 : 0;
            return line;
        }
        if (caret >= at + was.length) moved += now.length - was.length;
        at += line.length + 1;
        return now + line.slice(was.length);
    });
    return { text: out.join('\n'), caret: moved };
}

/** `items`, written from the first's `\`, as the list a text at the indentation `indent` ends
 * with: on lines of its own two spaces deeper, its items two deeper again. */
const nestedList = (options: string, items: string, indent: string, eol: string) =>
    `${eol}${indent}  \\list${options}{${eol}${indent}    ${items}${eol}${indent}  }${eol}${indent}`;

/** Increase level: the item goes into the item above it, at the end of the list ending it or in
 * a new one of its list's kind. The caret keeps its place in the item's text. */
export function increaseLevelChanges(source: string, from: number, to: number) {
    const { item, list, siblings, index } = itemAt(source, from, to);
    if (index === 0) throw refusal('edits.level-first-item');
    const above = siblings[index - 1]!;
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const indent = indentOf(source, above.start);
    const nested = endingList(source, above),
        last = nested && items(source, nested)?.at(-1);
    // Beside the nested list's last item as that one stands, else two levels deeper.
    const before = last ? apart(source, last) : '';
    const deeper = last ? before.slice(before.lastIndexOf('\n') + 1) : `${indent}    `;
    const moved = movedTo(
        source.slice(item.start, item.close + 1),
        indentOf(source, item.start),
        deeper,
        from - item.start,
    );
    const at = last ? last.close + 1 : above.close;
    const insert = last
        ? before + moved.text
        : nestedList(kindOf(list.options), moved.text, indent, eol);
    return {
        changes: [
            { from: at, to: at, insert },
            { from: above.close + 1, to: item.close + 1, insert: '' },
        ],
        caret: at + insert.indexOf(moved.text) + moved.caret,
    };
}

/** Decrease level: the item comes out of its list to follow the item that list is in; the items
 * after it in that list stay after it, as its own nested list. */
export function decreaseLevelChanges(source: string, from: number, to: number) {
    const { item, list, siblings, index } = itemAt(source, from, to);
    const ownerStart = enclosingHeader(source, list.start, ['list', 'item']);
    const owner = ownerStart < 0 ? null : element(source, ownerStart);
    if (!owner || owner.name !== 'item') throw refusal('edits.level-outermost');
    const eol = source.includes('\r\n') ? '\r\n' : '\n';
    const indent = indentOf(source, owner.start);
    const after = siblings.slice(index + 1);
    const moved = movedTo(
        source.slice(item.start, item.close + 1),
        indentOf(source, item.start),
        indent,
        from - item.start,
    );
    // The items after it stood in a list in this item's owner, as deep as they do in this item.
    const rest = after.length
        ? nestedList(
              list.options,
              source.slice(after[0]!.start, after.at(-1)!.close + 1),
              indent,
              eol,
          )
        : '';
    // With nothing before it the whole list goes, with the spaces round it that no text of its
    // owner's follows.
    let end = list.close + 1;
    while (end < owner.close && /\s/.test(source[end]!)) ++end;
    const removal =
        index === 0
            ? {
                  from: back(source, list.start),
                  to: end === owner.close ? end : list.close + 1,
                  insert: '',
              }
            : { from: back(source, item.start), to: siblings.at(-1)!.close + 1, insert: '' };
    const at = owner.close + 1;
    const before = apart(source, owner);
    return {
        changes: [
            removal,
            { from: at, to: at, insert: before + moved.text.slice(0, -1) + rest + '}' },
        ],
        caret: at - (removal.to - removal.from) + before.length + moved.caret,
    };
}
