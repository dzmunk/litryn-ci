// Find and Replace on the page (EDITOR_APP "Find"): the query's matches in the source text, every
// one whose ends the text holds counted (a match in a command's name, an option or a comment is
// not), in one request whatever pages are left pending. The matches on exact pages are
// highlighted, each end rounded outward to the nearest stop; Next and Previous select them there,
// asking for a pending match's page alone first, and select an overset one in Source. Replace
// writes the current one and Replace All every one counted, each one Undo step, as the person's
// own input.
import { type FindQuery, findMatches } from '../edits/find_matches';
import { say } from '../messages/say';
import type { Outcome } from '../state/slices';
import { refused } from './property_commands';
import type { CommandContext } from './registry';
import { settle } from './settle';
import { preview, revealBody, showOnPage, textPlace } from './text_place';

/** A match counted: its source range, and its stops in the page's story where its pages are
 * exact, else the page left pending it stands on; neither when it is overset. */
interface Shown {
    from: number;
    to: number;
    stops?: [story: string, anchor: string, focus: string];
    page?: number;
}
/** What the find bar shows: how many matches are counted, which one is selected (1-based, 0 for
 * none), whether it is overset text and whether the source held more than were looked at. */
export interface PageFindResult {
    count: number;
    current: number;
    overset?: boolean;
    limited: boolean;
}
export interface PageFindRequest {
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

/** The matches the reply counts: each [k, page, target, anchor, focus] (-1 for none). */
function counted(found: unknown, matches: readonly { from: number; to: number }[]): Shown[] | null {
    const valid = (e: unknown): e is number[] =>
        Array.isArray(e) &&
        e.length === 5 &&
        e.every((v) => Number.isSafeInteger(v) && v >= -1) &&
        e[0] >= 0 &&
        e[0] < matches.length;
    if (!Array.isArray(found) || !found.every(valid)) return null;
    return found.map(([k, page, target, anchor, focus]) => ({
        ...matches[k!]!,
        ...(anchor! >= 0 ? { stops: [String(target), String(anchor), String(focus)] } : {}),
        ...(page! >= 0 ? { page: page! } : {}),
    })) as Shown[];
}

/** The matches for `query` the text holds, asked once per publication and query; null when a
 * newer request or a new revision overtook this one. */
async function matchesShown(
    context: CommandContext,
    query: FindQuery,
    ticket: number,
): Promise<Found | null> {
    const { services } = context;
    const p = preview(context);
    const current = services.session.current;
    const revision = current?.revision;
    if (!p || !revision || latest.get(services) !== ticket) return null;
    const asked = JSON.stringify([query.search, query.caseSensitive, query.wholeWord]);
    const key = JSON.stringify([revision, p.identity.publication, asked]);
    const known = found.get(services);
    if (known?.key === key) return known;
    const { matches, limited } = findMatches(services.source.text(), query, LOOKED);
    let shown: Shown[] = [];
    if (matches.length) {
        const result = await services.session.ask(() =>
            services.post('find', {
                document: current!.document,
                revision,
                ranges: matches.map((m) => [m.from, m.to]),
            }),
        );
        if (
            latest.get(services) !== ticket ||
            services.session.current?.revision !== revision ||
            preview(context)?.identity.publication !== p.identity.publication
        )
            return null;
        // Found in the publication the session holds, which the page shows once it is there.
        const list =
            !result.status && result.found?.publication === p.identity.publication
                ? counted(result.found.found, matches)
                : null;
        if (!list) return null;
        shown = list;
    }
    // After Replace, the match that follows is selected; the page drawn again keeps the selected
    // match where the same text still holds it.
    const after = selectAfter.get(services);
    selectAfter.delete(services);
    const was = known?.asked === asked ? known.shown[known.current] : undefined;
    let currentIndex = was ? shown.findIndex((m) => m.from === was.from && m.to === was.to) : -1;
    if (after !== undefined && shown.length) {
        currentIndex = Math.max(
            0,
            shown.findIndex((m) => m.from >= after),
        );
        select(context, shown[currentIndex]!);
    }
    const next = { key, asked, shown, limited, current: currentIndex };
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

/** Selects the match on the page, scrolled into view, or an overset one in Source. */
function select(context: CommandContext, match: Shown) {
    const { services } = context;
    if (!match.stops && match.page === undefined) {
        services.showSource();
        services.source.show(match.from, match.to);
        return true;
    }
    const p = preview(context);
    return !!p && !!match.stops && p.revealSelection(p.publication, ...match.stops);
}

function paint(context: CommandContext, f: Found | null) {
    const p = preview(context);
    const ends = (f?.shown ?? []).flatMap((m) => (m.stops ? [[m.stops[1], m.stops[2]]] : []));
    p?.findHighlights?.(p.publication, ends as [string, string][]);
}

/** Goes to match `index`: a match on a page left pending asks for that page alone, then the
 * matches are found again in the publication that brings. */
async function goTo(context: CommandContext, f: Found, index: number, request: PageFindRequest) {
    const { services } = context;
    const target = f.shown[index]!;
    f.current = index;
    if (target.page === undefined) {
        select(context, target);
        return f;
    }
    await services.session.askPage(target.page);
    await services.session.settled();
    const ticket = latest.get(services)!;
    const again = await matchesShown(context, request.query, ticket);
    if (!again) return null;
    const at = again.shown.findIndex((m) => m.from === target.from && m.to === target.to);
    if (at < 0) return again;
    again.current = at;
    const landed = again.shown[at]!;
    if (landed.page === undefined) select(context, landed);
    return again;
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

export async function pageFind(context: CommandContext, arg: unknown): Promise<Outcome> {
    const request = arg as PageFindRequest;
    const { services } = context;
    const ticket = (latest.get(services) ?? 0) + 1;
    latest.set(services, ticket);
    const blocked = await settle(services, 'page');
    if (blocked) return refused(blocked);
    let f = await matchesShown(context, request.query, ticket);
    if (!f || latest.get(services) !== ticket) return { kind: 'ok' };
    if (request.replace) {
        const all = request.replace === 'all';
        const after = await replaceShown(context, f, request.query, all);
        if (after === null) return refused(say('find.changed'));
        if (!all) selectAfter.set(services, after);
        const landed = await settle(services, 'page');
        if (landed) return refused(landed);
        f = await matchesShown(context, request.query, ticket);
        if (!f || latest.get(services) !== ticket) return { kind: 'ok' };
        if (all) await showOnPage(context, after, after);
    } else if (request.step && f.shown.length) {
        const index = await stepTo(context, f, request.step);
        if (latest.get(services) !== ticket) return { kind: 'ok' };
        f = await goTo(context, f, index, request);
        if (!f || latest.get(services) !== ticket) return { kind: 'ok' };
    }
    paint(context, f);
    const chosen = f.shown[f.current];
    request.report({
        count: f.shown.length,
        current: f.current + 1,
        ...(chosen && !chosen.stops && chosen.page === undefined ? { overset: true } : {}),
        limited: f.limited,
    });
    return { kind: 'ok' };
}

/** The find bar closed: its highlights leave the page. */
export function pageFindClose(context: CommandContext): Outcome {
    const { services } = context;
    latest.set(services, (latest.get(services) ?? 0) + 1);
    found.delete(services);
    selectAfter.delete(services);
    paint(context, null);
    return { kind: 'ok' };
}
