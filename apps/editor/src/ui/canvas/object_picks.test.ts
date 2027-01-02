import { test } from 'node:test';
import assert from 'node:assert/strict';
import { objectSpecs } from '../../commands/object_commands';
import { objectKey } from '../../edits/geometry';
import { objectByKey } from '../../edits/object_change';
import { say } from '../../messages/say';
import type { PublishingState } from '../../protocol';
import { heldReading, reading, type Read } from '../../testing/held_reading';
import { lastFrame } from '../pages/story_capacity';
import { objectPicks } from './object_picks';

const pick = objectSpecs.find((s) => s.id === 'object.pick')!;

/** A page whose story `notes` runs into the frame `note`, with a shape with no id (#1) after it;
 * `more` shapes written before them renumber every `#N`. Without `framed`, `note` is gone. */
function page(more = 0, framed = true): PublishingState {
    const nodes = Array.from({ length: more + 2 }, () => ({ kind: 'graphic', owner: 0 }));
    const side = ['1', '1', '1', '1'].map((numerator) => ({ numerator, denominator: '1' }));
    return {
        outcome: 0,
        values: [],
        images: [],
        stories: [{ id: 'notes' }],
        frames: framed ? [{ id: 'note', node: null, page: 0, story: 0, next: null }] : [],
        pages: [{ id: 'cover' }],
        owners: [{ kind: 'page', id: 'cover' }],
        graphics: nodes.map((_, at) => ({
            id: '',
            node: at,
            page: 0,
            shape: 'rectangle',
            lengths: side,
        })),
        nodes,
    } as unknown as PublishingState;
}

const pause = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));

/** The page's choices at revision 4 while what was typed still lands and the reading of revision
 * 3 is held: what was chosen, what was said, and the controls that let them land. */
function typing(now: PublishingState) {
    const fixture = heldReading(reading('3', page()), reading('4', now));
    const typed = fixture.context.services.input.continuation as { active: boolean };
    Object.assign(typed, { active: true, pending: 1 });
    const chosen: string[] = [],
        said: string[] = [],
        coming = { command: false };
    const graph = () => (fixture.read.publishing as Read).graph as PublishingState;
    const picks = objectPicks({
        commands: {
            run: async (_, arg) => (await pick.run!(fixture.context, arg)) ?? { kind: 'ok' },
        },
        events: fixture.events,
        pending: () => typed.active,
        settled: () => !coming.command,
        graph,
        read: async () => {},
        choose: (object) => void chosen.push(objectKey(object)),
        say: (why) => void said.push(why),
    });
    const landTyping = () => Object.assign(typed, { active: false, pending: 0 });
    return { ...fixture, picks, chosen, said, coming, graph, landTyping };
}

test('a press on an object while typed text lands chooses it once the text and the reading have', async () => {
    const at = typing(page());
    const object = objectByKey(at.graph(), '#1');
    const pressed = at.picks.pick(object);
    assert.equal(pressed instanceof Promise, true, 'the press is taken, and waits');
    const first = await Promise.race([at.asked.then(() => 'read'), pause(80).then(() => 'typing')]);
    assert.equal(first, 'typing', 'nothing is read before what was typed lands');
    at.landTyping();
    await Promise.race([at.asked, pressed]);
    assert.deepEqual(at.chosen, [], 'nothing is chosen before the reading lands');
    at.land();
    assert.equal(await pressed, true);
    assert.deepEqual([at.chosen, at.said], [['#1'], []]);
});

test('a press while nothing typed lands chooses at once', () => {
    const at = typing(page());
    at.landTyping();
    assert.equal(at.picks.pick(objectByKey(at.graph(), '#1')), true);
    assert.deepEqual(at.chosen, ['#1']);
});

test('Escape in text just typed, whose page is not read yet, chooses its frame once it is', async () => {
    const at = typing(page());
    at.landTyping();
    at.coming.command = true;
    const pressed = at.picks.pick(objectByKey(at.graph(), 'note'));
    await Promise.race([at.asked, pressed]);
    assert.deepEqual(at.chosen, [], 'nothing is chosen on what the page was');
    at.land();
    assert.equal(await pressed, true);
    assert.deepEqual([at.chosen, at.said], [['note'], []]);
});

test('Select Frame, pressed while typed text lands, chooses the frame the story runs out of then', async () => {
    const at = typing(page(1));
    const pressed = at.picks.later({ find: (graph) => lastFrame(graph, 'notes') });
    at.landTyping();
    await Promise.race([at.asked, pressed]);
    at.land();
    assert.equal(await pressed, true);
    assert.deepEqual([at.chosen, at.said], [['note'], []]);
});

test('a choice is refused where its key may name another object now, and said gone when it is', async () => {
    // Negative controls: `#1` pressed before two shapes were written before it, and a Select
    // Frame whose story no longer runs into a frame, choose nothing.
    for (const [now, asked, why] of [
        [
            page(2),
            (at: ReturnType<typeof typing>) => at.picks.pick(objectByKey(at.graph(), '#1')),
            'canvas.select-again',
        ],
        [
            page(0, false),
            (at: ReturnType<typeof typing>) =>
                at.picks.later({ find: (graph) => lastFrame(graph, 'notes') }),
            'canvas.object-gone',
        ],
    ] as const) {
        const at = typing(now);
        const pressed = asked(at);
        at.landTyping();
        await Promise.race([at.asked, pressed]);
        at.land();
        assert.equal(await pressed, false);
        assert.deepEqual([at.chosen, at.said], [[], [say(why)]]);
    }
});

test('a story’s or a page’s row chooses it at once, or once what is on its way has landed', async () => {
    for (const [list, id] of [
        ['stories', 'notes'],
        ['pages', 'cover'],
    ] as const) {
        const at = typing(page(1));
        const taken: string[] = [];
        const row = () => at.picks.row(list, id, at.graph(), (key) => void taken.push(key));
        const pressed = row();
        at.landTyping();
        await Promise.race([at.asked, pressed]);
        assert.deepEqual(taken, [], 'nothing is chosen before the reading lands');
        at.land();
        assert.equal(await pressed, true);
        assert.deepEqual([taken, at.chosen, at.said], [[id], [], []]);
        const now = row();
        assert.deepEqual(taken, [id, id], 'at once with nothing on its way');
        assert.equal(await now, true);
        at.coming.command = true;
        const waits = row();
        assert.deepEqual(taken, [id, id], 'not while a command, an Undo say, is');
        assert.equal(await waits, true);
        assert.deepEqual([taken, at.said], [[id, id, id], []]);
    }
});

test('a page gone once typed text lands is said to be gone', async () => {
    const at = typing({ ...page(), pages: [] });
    const taken: string[] = [];
    const pressed = at.picks.row('pages', 'cover', at.graph(), (id) => void taken.push(id));
    at.landTyping();
    await Promise.race([at.asked, pressed]);
    at.land();
    assert.equal(await pressed, false);
    assert.deepEqual([taken, at.said], [[], [say('publishing.page-gone')]]);
});
