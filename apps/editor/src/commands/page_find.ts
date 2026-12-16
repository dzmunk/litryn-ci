// Find and Replace on the page (EDITOR_APP "Find"): the query's matches in the source
// text, each mapped by the session to its place in the page's text (a match in a command's name,
// an option or a comment has none, and the page neither shows nor counts it). The matches are
// highlighted on the page, Next and Previous select them there, Replace writes the current one and
// Replace All every one the page shows, each one Undo step, as the person's own input.
import { type FindQuery, findMatches } from '../edits/find_matches';
import { say } from '../messages/say';
import type { Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { CommandContext, CommandSpec } from './registry';
import { settle } from './settle';
import { preview, revealBody, showOnPage, textPlace } from './text_place';

/** A match the page shows: its source range and its stops in the page's story. */
interface Shown {
    from: number;
    to: number;
    story: string;
    anchor: string;
    focus: string;
}
/** What the find bar shows: how many matches the page shows, which one is selected (1-based, 0
 * for none) and whether the source held more than were looked at. */
export interface PageFindResult {
    count: number;
    current: number;
    limited: boolean;
}
interface PageFindRequest {
    query: FindQuery;
    /** 1 the next match, -1 the previous, 0 the matches shown only. */
    step: -1 | 0 | 1;
    /** Replace the current match (and go to the next), or every match the page shows. */
    replace?: 'one' | 'all';
    report(result: PageFindResult): void;
}

/** Matches looked at in the source; a count beyond shows with a `+`. */
const LOOKED = 10000;

/** The matches of one query at one publication, and the selected one. */
interface Found {
    key: string;
    /** The query alone. */
    asked: string;
    shown: Shown[];
    limited: boolean;
    current: number;
}
const found = new WeakMap<object, Found>();
/** Each request's number: a newer one stops an older one's mapping. */
const latest = new WeakMap<object, number>();
/** Where Replace left the caret: the next mapping selects the first match from there. */
const selectAfter = new WeakMap<object, number>();

/** The page's matches for `query`, mapped once per publication and query; null when a newer
 * request or a new revision overtook this one. */
async function matchesShown(
    context: CommandContext,
    query: FindQuery,
    ticket: number,
): Promise<Found | null> {
    const { services } = context;
    const p = preview(context);
    const revision = services.session.current?.revision;
    if (!p || !revision) return null;
    const asked = JSON.stringify([query.search, query.caseSensitive, query.wholeWord]);
    const key = JSON.stringify([revision, p.identity.publication, asked]);
    const known = found.get(services);
    if (known?.key === key) return known;
    const { matches, limited } = findMatches(services.source.text(), query, LOOKED);
    const shown: Shown[] = [];
    for (const match of matches) {
        if (latest.get(services) !== ticket) return null;
        const result = await services.session.ask(() =>
            services.post('reveal', revealBody(context, null, match.from, match.to)),
        );
        if (services.session.current?.revision !== revision) return null;
        if (result.status || !result.reveal || result.reveal[4] !== p.identity.publication)
            continue;
        const [story, anchor, focus] = result.reveal.slice(7) as [string, string, string];
        // A match the page holds only one end of (it spans a command) is not shown.
        if (anchor === focus) continue;
        shown.push({ ...match, story, anchor, focus });
    }
    // After Replace, the match that follows is selected; the page drawn again keeps the selected
    // match where the same text still holds it.
    const after = selectAfter.get(services);
    selectAfter.delete(services);
    const was = known?.asked === asked ? known.shown[known.current] : undefined;
    let current = was ? shown.findIndex((m) => m.from === was.from && m.to === was.to) : -1;
    if (after !== undefined && shown.length) {
        current = Math.max(
            0,
            shown.findIndex((m) => m.from >= after),
        );
        select(context, shown[current]!);
    }
    const next = { key, asked, shown, limited, current };
    found.set(services, next);
    return next;
}

/** The match a step selects: from the selected one, else from the caret's place. */
async function stepTo(context: CommandContext, f: Found, step: -1 | 1) {
    const count = f.shown.length;
    if (f.current >= 0) return (f.current + step + count) % count;
    const place = await textPlace(context);
    const at = typeof place === 'string' ? 0 : place.from;
    if (step > 0) {
        const i = f.shown.findIndex((m) => m.from >= at);
        return i < 0 ? 0 : i;
    }
    const before = f.shown.findLastIndex((m) => m.to <= at);
    return before < 0 ? count - 1 : before;
}

/** Selects the match on the page, scrolled into view. */
function select(context: CommandContext, match: Shown) {
    const p = preview(context);
    return !!p && p.revealSelection(p.publication, match.story, match.anchor, match.focus);
}

function paint(context: CommandContext, f: Found | null) {
    const p = preview(context);
    p?.findHighlights?.(p.publication, f ? f.shown.map((m) => [m.anchor, m.focus]) : []);
}

async function replaceShown(context: CommandContext, f: Found, query: FindQuery, all: boolean) {
    const { source } = context.services;
    const text = source.text();
    const chosen = all ? f.shown : f.current >= 0 ? [f.shown[f.current]!] : [];
    const changes = chosen
        // The text matched is still there: an edit since the matches were found refuses it.
        .filter((m) => findMatches(text.slice(m.from, m.to), query, 1).matches.length)
        .map((m) => ({ from: m.from, to: m.to, insert: query.replace }));
    if (!changes.length) return null;
    source.edit(changes, undefined, 'input.replace');
    return changes[changes.length - 1]!.from + query.replace.length;
}

async function pageFind(context: CommandContext, arg: unknown): Promise<Outcome> {
    const request = arg as PageFindRequest;
    const { services } = context;
    const ticket = (latest.get(services) ?? 0) + 1;
    latest.set(services, ticket);
    const blocked = await settle(services, 'whole');
    if (blocked) return refused(blocked);
    let f = await matchesShown(context, request.query, ticket);
    if (!f) return { kind: 'ok' };
    if (request.replace) {
        const all = request.replace === 'all';
        const after = await replaceShown(context, f, request.query, all);
        if (after === null) return refused(say('find.changed'));
        if (!all) selectAfter.set(services, after);
        const landed = await settle(services, 'whole');
        if (landed) return refused(landed);
        f = await matchesShown(context, request.query, ticket);
        if (!f) return { kind: 'ok' };
        if (all) await showOnPage(context, after, after);
    } else if (request.step && f.shown.length) {
        f.current = await stepTo(context, f, request.step);
        if (latest.get(services) !== ticket) return { kind: 'ok' };
        select(context, f.shown[f.current]!);
    }
    paint(context, f);
    request.report({ count: f.shown.length, current: f.current + 1, limited: f.limited });
    return { kind: 'ok' };
}

/** The find bar closed: its highlights leave the page. */
function pageFindClose(context: CommandContext): Outcome {
    const { services } = context;
    latest.set(services, (latest.get(services) ?? 0) + 1);
    found.delete(services);
    selectAfter.delete(services);
    paint(context, null);
    return { kind: 'ok' };
}

export const pageFindSpecs: readonly CommandSpec[] = [
    {
        id: 'find.page',
        label: 'Find on the Page',
        scope: 'application',
        // Typing in the find bar marks the matches; a step or Replace goes to one.
        shows: (arg) => {
            const { step, replace } = arg as PageFindRequest;
            return !!(step || replace);
        },
        run: pageFind,
    },
    {
        id: 'find.page-close',
        label: 'Close Find on the Page',
        scope: 'application',
        shows: false,
        run: pageFindClose,
    },
];
