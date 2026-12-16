// A press made while typing lands keeps its place in the text (EDITOR_APP "One keyboard owner"):
// `litrynTextPlaces` against a text whose every character is known by itself, so where a place must
// be is read from the characters round it, whatever was typed, deleted, split or joined meanwhile.
import { test } from 'node:test';
import assert from 'node:assert/strict';

Object.assign(globalThis, { window: globalThis });
// @ts-expect-error The page's script declares no types; it names itself on the window.
await import('../../../../app/native_geometry.js');

type Stops = [number, number];
interface Place {
    story: string;
    at: number;
    target: number;
    after: boolean;
}
interface Places {
    place(id: number, stops: Stops | null): Place;
    follow(place: Place, stops: Stops | null, anywhere?: boolean): Place | null;
    stopAt(place: Place): number | null;
}
const { litrynTextPlaces } = window as never as {
    litrynTextPlaces(data: object, geometry: object): Places;
};

/** Stories of paragraphs of characters, each a number of its own; a caret stands before a
 * paragraph's character `at`, or after its last. */
type Story = { id: string; paragraphs: number[][] };
type Caret = { story: number; paragraph: number; at: number };

let revisions = 0;
/** A publication of the text: an edit target for each paragraph, a stop for each caret. */
function publication(stories: Story[]) {
    const revision = ++revisions;
    const stops: { caret: Caret; target: number; logical: bigint; after: boolean }[] = [];
    const edits: [number, number][] = [],
        told: object[] = [];
    stories.forEach(({ id, paragraphs }, story) => {
        told.push({ id, firstTarget: edits.length, targetCount: paragraphs.length });
        let start = 0;
        paragraphs.forEach((text, paragraph) => {
            for (let at = 0; at <= text.length; ++at)
                stops.push({
                    caret: { story, paragraph, at },
                    target: edits.length,
                    logical: BigInt(start + at),
                    after: at > 0,
                });
            edits.push([start, text.length]);
            start += text.length;
        });
    });
    const places = litrynTextPlaces(
        { version: 3, revision, stories: told, native: { edits } },
        {
            stop: (id: number) => stops[id],
            targetPlace: (target: number, logical: number) => {
                const id = stops.findIndex(
                    (s) => s.target === target && s.logical === BigInt(logical),
                );
                return id < 0 ? null : id;
            },
        },
    );
    const same = (a: Caret, b: Caret) =>
        a.story === b.story && a.paragraph === b.paragraph && a.at === b.at;
    return { places, stops, idOf: (caret: Caret) => stops.findIndex((s) => same(s.caret, caret)) };
}

/** The same small sequence each run. */
function dice(seed: number) {
    return (sides: number) => {
        seed = (Math.imul(seed, 1103515245) + 12345) >>> 0;
        return (seed >>> 8) % sides;
    };
}

/** Types, breaks, deletes or replaces a range at the selection's start, as the worker does: the
 * caret it leaves. */
function edit(story: Story, from: Caret, to: Caret, kind: number, fresh: () => number): Caret {
    const { paragraphs } = story;
    let { paragraph, at } = from;
    const joinNext = () => {
        paragraphs[paragraph]!.push(...paragraphs[paragraph + 1]!);
        paragraphs.splice(paragraph + 1, 1);
    };
    const ranged = from.paragraph !== to.paragraph || from.at !== to.at;
    if (ranged) {
        const tail = paragraphs[to.paragraph]!.slice(to.at);
        paragraphs[paragraph] = [...paragraphs[paragraph]!.slice(0, at), ...tail];
        paragraphs.splice(paragraph + 1, to.paragraph - paragraph);
    }
    const text = paragraphs[paragraph]!;
    if (kind === 0) text.splice(at++, 0, fresh());
    else if (kind === 1) {
        paragraphs.splice(paragraph, 1, text.slice(0, at), text.slice(at));
        paragraph++;
        at = 0;
    } else if (!ranged && kind === 2) {
        if (at) text.splice(--at, 1);
        else if (paragraph) {
            at = paragraphs[--paragraph]!.length;
            joinNext();
        }
    } else if (!ranged && kind === 3) {
        if (at < text.length) text.splice(at, 1);
        else if (paragraph + 1 < paragraphs.length) joinNext();
    }
    return { ...from, paragraph, at };
}

/** The characters on either side of a caret. */
const beside = (stories: Story[], { story, paragraph, at }: Caret) => {
    const text = stories[story]!.paragraphs[paragraph]!;
    return [text[at - 1], text[at]] as const;
};

/** Two stories of a few short paragraphs, a press somewhere in them and the caret in the first,
 * then up to four edits there, the caret moved or a range selected now and then: the text after
 * them, the press's place followed through them, and the characters it has to stand between. */
function round(roll: (sides: number) => number, fresh: () => number) {
    const characters = () => Array.from({ length: roll(5) }, fresh);
    const stories: Story[] = ['a', 'b'].map((id) => ({
        id,
        paragraphs: Array.from({ length: 1 + roll(3) }, characters),
    }));
    let page = publication(stories);
    const pressed = page.stops[roll(page.stops.length)]!.caret;
    const start = { story: 0, paragraph: 0, at: 0 };
    let selection: [Caret, Caret] = [start, start];
    const ids = () => selection.map((c) => page.idOf(c)) as Stops;
    const select = () => {
        const stops = page.stops.filter((s) => s.caret.story === 0);
        const a = roll(stops.length),
            b = roll(2) ? a : roll(stops.length);
        selection = [stops[Math.min(a, b)]!.caret, stops[Math.max(a, b)]!.caret];
    };
    select();
    let place: Place | null = page.places.place(page.idOf(pressed), ids()),
        between = beside(stories, pressed);
    for (let step = 1 + roll(4); step && place; --step) {
        if (!roll(3)) {
            select();
            place = page.places.follow(place, ids());
            assert(place, 'a caret moved changes no text');
        }
        // A place at the caret itself stays with it: what is typed there comes before it.
        const stays = page.idOf(selection[1]) === page.places.stopAt(place);
        const at = edit(stories[0]!, selection[0], selection[1], roll(4), fresh);
        selection = [at, at];
        if (stays) between = beside(stories, at);
        page = publication(stories);
        place = page.places.follow(place, ids());
    }
    return { paragraphs: stories[pressed.story]!.paragraphs, pressed, page, place, between };
}

test('a place keeps to the characters round it through typing, breaks, deletions and replacements', () => {
    const roll = dice(7);
    let character = 0,
        kept = 0,
        gone = 0;
    for (let i = 0; i < 3000; ++i) {
        const { paragraphs, pressed, page, place, between } = round(roll, () => ++character);
        const [before, after] = between;
        const where = (c?: number) =>
            paragraphs.flatMap((p, paragraph) =>
                c !== undefined && p.includes(c) ? [{ paragraph, at: p.indexOf(c) }] : [],
            )[0];
        const left = where(before),
            right = where(after);
        if (!place) {
            // Dropped only where a character beside it was deleted, or its empty paragraph.
            assert(
                (before === undefined && after === undefined) ||
                    (before !== undefined && !left) ||
                    (after !== undefined && !right),
                `round ${i}: dropped though the text round it stands`,
            );
            gone++;
            continue;
        }
        const id = page.places.stopAt(place);
        assert.notEqual(id, null, `round ${i}: no stop`);
        const stands = page.stops[id!]!.caret;
        assert.equal(stands.story, pressed.story);
        // Right after the character before it or right before the one after it; with neither left,
        // at the place where they were deleted.
        const touches =
            (left && stands.paragraph === left.paragraph && stands.at === left.at + 1) ||
            (right && stands.paragraph === right.paragraph && stands.at === right.at);
        assert(touches || (!left && !right), `round ${i}: it moved to other text`);
        if (touches) kept++;
    }
    assert(kept > 1500 && gone > 20, `${kept} kept, ${gone} gone`);
});

test('after a command that may act elsewhere a place is kept where it is certain, else dropped', () => {
    const before = publication([{ id: 'a', paragraphs: [[1, 2, 3, 4, 5, 6]] }]);
    const caret = (at: number) => ({ story: 0, paragraph: 0, at });
    const placed = (at: number) => before.places.place(before.idOf(caret(at)), [3, 3]);
    // An Undo took 2 and 3 out, its caret left there: what is on either side is certain.
    const undone = publication([{ id: 'a', paragraphs: [[1, 4, 5, 6]] }]);
    const follow = (at: number) => {
        const place = undone.places.follow(placed(at), [1, 1], true);
        return place && undone.stops[undone.places.stopAt(place)!]!.caret.at;
    };
    assert.deepEqual([0, 1, 2, 3, 4, 6].map(follow), [0, 1, null, 1, 2, 4]);
    // A format changes no text: every place is kept, in the text it cut in three as well.
    const bold = publication([
        {
            id: 'a',
            paragraphs: [
                [1, 2],
                [3, 4],
                [5, 6],
            ],
        },
    ]);
    for (let at = 0; at <= 6; ++at) {
        const place = bold.places.follow(placed(at), [4, 6], true)!;
        const { logical } = bold.stops[bold.places.stopAt(place)!]!;
        assert.equal(logical, BigInt(at));
    }
    // Another story's text says nothing of this one's, and a story gone takes its places with it.
    assert.equal(
        publication([{ id: 'b', paragraphs: [[1]] }]).places.follow(placed(2), null),
        null,
    );
});
