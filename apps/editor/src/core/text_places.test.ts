// A press made while typing lands keeps its place in the text (EDITOR_APP "One keyboard owner"):
// `litrynTextPlaces` against a text whose every character is known by itself, so where a place must
// be is read from the characters round it, whatever was typed, deleted, split or joined meanwhile.
// The text's rows are read as a page reads them (app/native_snapshot.js).
import { test } from 'node:test';
import assert from 'node:assert/strict';

Object.assign(globalThis, { window: globalThis });
// @ts-expect-error The page's script declares no types; it names itself on the window.
await import('../../../../app/native_geometry.js');
// @ts-expect-error As above.
await import('../../../../app/native_same_ends.js');
// @ts-expect-error As above.
await import('../../../../app/native_snapshot.js');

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
    named(target: number): { story: string; target: number };
    numbered(named: { story: string; target: number }): number | null;
}
const { litrynTextPlaces, litrynSnapshot } = window as never as {
    litrynTextPlaces(data: object, geometry: object): Places;
    litrynSnapshot(raw: object): object;
};
const hex = (id: string) =>
    Array.from(new TextEncoder().encode(id), (byte) => byte.toString(16).padStart(2, '0')).join('');

/** Stories of paragraphs of characters, each a number of its own, some of them `bold`; a caret
 * stands before a paragraph's character `at`, or after its last. */
type Story = { id: string; paragraphs: number[][]; bold?: Set<number> };
type Caret = { story: number; paragraph: number; at: number };

/** A paragraph's texts: one for each run of characters that are bold, or are not. */
const cut = (paragraph: number[], bold?: Set<number>) =>
    paragraph.reduce<number[][]>(
        (texts, c) => {
            const last = texts.at(-1)!;
            if (last.length && bold?.has(last[0]!) !== bold?.has(c)) texts.push([c]);
            else last.push(c);
            return texts;
        },
        [[]],
    );

let revisions = 0;
/** A publication of the text: an edit target for each of its texts, a stop for each caret. */
function publication(stories: Story[]) {
    const revision = ++revisions;
    const stops: { caret: Caret; target: number; logical: bigint; after: boolean }[] = [];
    const edits: [bytes: number, next: number, targets: number[]][] = [],
        texts: number[][] = [],
        told: object[] = [];
    stories.forEach(({ id, paragraphs, bold }, story) => {
        const first = texts.length;
        let start = 0;
        paragraphs.forEach((characters, paragraph) => {
            const targets: number[] = [];
            let from = 0;
            for (const text of cut(characters, bold)) {
                for (let at = 0; at <= text.length; ++at)
                    stops.push({
                        caret: { story, paragraph, at: from + at },
                        target: texts.length,
                        logical: BigInt(start + at),
                        after: at > 0,
                    });
                targets.push(from, text.length);
                texts.push(text);
                start += text.length;
                from += text.length;
            }
            edits.push([characters.length, 0, targets]);
        });
        told.push({
            id: hex(id),
            evaluation: '1',
            targets: texts.length - first,
            overset: false,
            rows: paragraphs.length,
            bytes: start,
            start: 0,
        });
    });
    const places = litrynTextPlaces(
        litrynSnapshot({
            version: 8,
            revision,
            stories: told,
            native: { edits: [...edits, null] },
        }),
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
    const idOf = (caret: Caret) => stops.findIndex((s) => same(s.caret, caret));
    return { places, stops, texts, idOf };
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

/** Where the two characters a caret stood between now are, and whether `caret` stands right after
 * the one or right before the other. */
function between(paragraphs: number[][], characters: readonly (number | undefined)[]) {
    const [left, right] = characters.map(
        (c) =>
            paragraphs.flatMap((p, paragraph) =>
                c !== undefined && p.includes(c) ? [{ paragraph, at: p.indexOf(c) }] : [],
            )[0],
    );
    const touches = (caret: Caret) =>
        (!!left && caret.paragraph === left.paragraph && caret.at === left.at + 1) ||
        (!!right && caret.paragraph === right.paragraph && caret.at === right.at);
    return { left, right, touches };
}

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
        stood = beside(stories, pressed);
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
        if (stays) stood = beside(stories, at);
        page = publication(stories);
        place = page.places.follow(place, ids());
    }
    return { paragraphs: stories[pressed.story]!.paragraphs, pressed, page, place, stood };
}

test('a place keeps to the characters round it through typing, breaks, deletions and replacements', () => {
    const roll = dice(7);
    let character = 0,
        kept = 0,
        gone = 0;
    for (let i = 0; i < 3000; ++i) {
        const { paragraphs, pressed, page, place, stood } = round(roll, () => ++character);
        const [before, after] = stood;
        const { left, right, touches } = between(paragraphs, stood);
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
        assert(touches(stands) || (!left && !right), `round ${i}: it moved to other text`);
        if (touches(stands)) kept++;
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
    const whole = publication([{ id: 'a', paragraphs: [[1, 2, 3, 4, 5, 6]] }]);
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
        const place = bold.places.follow(whole.places.place(at, [3, 3]), [4, 6], true)!;
        const { logical } = bold.stops[bold.places.stopAt(place)!]!;
        assert.equal(logical, BigInt(at));
    }
    // Nor does one that cuts the text before a paragraph's start take a place there back over it.
    const two = [
        [1, 2, 3],
        [4, 5],
    ];
    const start = { story: 0, paragraph: 1, at: 0 };
    const plain = publication([{ id: 'a', paragraphs: two }]),
        marked = publication([{ id: 'a', paragraphs: two, bold: new Set([2, 3]) }]);
    for (const stops of [null, [marked.idOf(caret(3)), marked.idOf(caret(3))] as Stops]) {
        const place = marked.places.follow(
            plain.places.place(plain.idOf(start), null),
            stops,
            true,
        );
        assert.deepEqual(marked.stops[marked.places.stopAt(place!)!]!.caret, start);
    }
    // Another story's text says nothing of this one's, and a story gone takes its places with it.
    assert.equal(
        publication([{ id: 'b', paragraphs: [[1]] }]).places.follow(placed(2), null),
        null,
    );
});

/** A change made elsewhere than at the page's caret: an edit of the text between `from` and `to`,
 * or, `kind` 4, its characters made bold, or bold no more. */
function elsewhere(story: Story, from: Caret, to: Caret, kind: number, fresh: () => number) {
    if (kind < 4) return edit(story, from, to, kind, fresh);
    story.paragraphs.forEach((text, paragraph) => {
        const first = paragraph === from.paragraph ? from.at : 0,
            last = paragraph === to.paragraph ? to.at : text.length;
        if (paragraph < from.paragraph || paragraph > to.paragraph) return;
        for (const c of text.slice(first, last)) if (!story.bold!.delete(c)) story.bold!.add(c);
    });
    return to;
}

test('a place behind a change made elsewhere stays with the text it stands in', () => {
    const roll = dice(23);
    const told = [1, 2].map((changes) => ({ changes, right: 0, dropped: 0, gone: 0, deceived: 0 }));
    let character = 0;
    const fresh = () => ++character;
    for (let i = 0; i < 4000; ++i) {
        const paragraphs = Array.from({ length: 3 + roll(4) }, () =>
            Array.from({ length: roll(12) }, fresh),
        );
        const bold = new Set(paragraphs.flat().filter(() => !roll(6)));
        const story: Story = { id: 'a', paragraphs, bold };
        const before = publication([story]);
        const pressed = roll(before.stops.length),
            { caret, target } = before.stops[pressed]!,
            own = before.texts[target]!.join();
        const stood = beside([story], caret),
            place = before.places.place(pressed, null);
        // One change, or two before a page shows them: each makes a revision.
        const tally = told[roll(2)]!;
        let at = caret,
            after = before;
        for (let left = tally.changes; left; --left) {
            const { stops } = after;
            const first = roll(stops.length),
                last = roll(2) ? first : first + roll(stops.length - first);
            at = elsewhere(story, stops[first]!.caret, stops[last]!.caret, roll(5), fresh);
            after = publication([story]);
        }
        // The page may show a caret where the change was, or none.
        const stops: Stops | null = roll(2) ? [after.idOf(at), after.idOf(at)] : null;
        const followed = after.places.follow(place, stops, true);
        const stands = !!own && after.texts.some((text) => text.join() === own);
        const { left, right, touches } = between(paragraphs, stood);
        const id = followed && after.places.stopAt(followed);
        if (!followed) tally[stands ? 'dropped' : 'gone']++;
        else if (touches(after.stops[id!]!.caret)) tally.right++;
        else if (own && (left || right)) {
            // Only another text as long as its own, where that stood, is taken for it.
            assert(!stands, `round ${i}: it moved to other text`);
            tally.deceived++;
        }
    }
    const [one, two] = told as [(typeof told)[0], (typeof told)[0]];
    assert(one.right > 1500 && one.dropped < 5 && one.deceived < 10, JSON.stringify(one));
    assert(two.right > 900 && two.dropped < 250 && two.deceived < 10, JSON.stringify(two));
});

test('a target named by its story is the same one whatever the stories before it hold', () => {
    // A header's copies on pages pending hold no text until those pages are completed.
    const text = [
        [1, 2, 3],
        [4, 5],
    ];
    const copy = (id: string, paragraphs: number[][]) => ({ id, paragraphs });
    const stopped = publication([copy('p1', [[6]]), copy('p2', []), copy('body', text)]),
        completed = publication([copy('p1', [[6]]), copy('p2', [[6], [7]]), copy('body', text)]);
    const second = stopped.places.named(2);
    assert.deepEqual(second, { story: hex('body'), target: 1 });
    assert.equal(stopped.places.numbered(second), 2);
    assert.equal(completed.places.numbered(second), 4);
    assert.deepEqual(completed.texts[4], stopped.texts[2]);
    // One that a publication does not hold has no number there.
    const late = completed.places.named(2);
    assert.deepEqual(late, { story: hex('p2'), target: 1 });
    assert.equal(stopped.places.numbered(late), null);
    assert.equal(stopped.places.numbered({ story: hex('gone'), target: 0 }), null);
});
