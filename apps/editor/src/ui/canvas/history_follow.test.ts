import { test } from 'node:test';
import assert from 'node:assert/strict';
import type { Registry } from '../../commands/registry';
import type { PublishingState } from '../../protocol';
import { createEvents } from '../../state/events';
import type { TextObject } from '../../state/slices';
import { historyFollower } from './history_follow';

const object = (figure: number, start: number): TextObject => ({
    story: 'text',
    figure,
    page: 0,
    command: 'rectangle',
    free: true,
    inLine: false,
    align: 'center',
    sized: true,
    outlined: true,
    source: [start, start + 20],
    options: [],
});

// The page as the follower reads it: the revision shown, the graph read and its objects, and the
// window a person's press or key reaches.
function page() {
    const events = createEvents();
    const chosen: string[] = [];
    const pressed: (() => void)[] = [];
    const view = {
        addEventListener: (_type: string, made: () => void) => pressed.push(made),
        removeEventListener: () => {},
    };
    const p = {
        events,
        chosen,
        press: () => pressed.forEach((made) => made()),
        // The command's part loading, before it chooses.
        loading: Promise.resolve(),
        current: { document: '1', revision: '2' },
        graph: '1:1',
        objects: [] as TextObject[],
    };
    const follow = historyFollower({
        events,
        commands: {
            run: async (name: string, arg?: unknown) => {
                if (name !== 'object.select-in-text') return { kind: 'ok' };
                const { key, wanted } = arg as { key: string; wanted: () => boolean };
                await p.loading;
                if (wanted()) chosen.push(key);
                return { kind: 'ok' };
            },
        } as unknown as Registry,
        frame: () => ({ contentWindow: view }) as unknown as HTMLIFrameElement,
        current: () => p.current,
        graph: () => ({ outcome: 0 }) as PublishingState,
        read: (document, revision) => p.graph === `${document}:${revision}`,
        reading: () => false,
        textObjects: () => p.objects,
        held: () => '',
        select: () => {},
    });
    return { ...p, follow, state: p };
}

test('an object a change wrote is chosen once the publication of its revision is read, by where its call starts', async () => {
    const p = page();
    p.events.emit('object-written', { start: 40, revision: '2' });
    await p.follow();
    assert.deepEqual(p.chosen, [], 'not before its revision is read');
    p.state.graph = '1:2';
    p.state.objects = [object(0, 40), object(1, 10)];
    await p.follow();
    assert.deepEqual(p.chosen, ['text 0']);
    await p.follow();
    assert.deepEqual(p.chosen, ['text 0'], 'once');
});

test('a later revision shown first, a start two objects or none hold, or a press since chooses nothing', async () => {
    const later = page();
    later.events.emit('object-written', { start: 40, revision: '2' });
    later.state.current = { document: '1', revision: '3' };
    later.state.graph = '1:3';
    later.state.objects = [object(0, 40)];
    await later.follow();
    assert.deepEqual(later.chosen, []);
    for (const objects of [[object(0, 40), object(1, 40)], [object(0, 41)]]) {
        const p = page();
        p.events.emit('object-written', { start: 40, revision: '2' });
        p.state.graph = '1:2';
        p.state.objects = objects;
        await p.follow();
        assert.deepEqual(p.chosen, []);
    }
    const pressed = page();
    pressed.events.emit('object-written', { start: 40, revision: '2' });
    pressed.press();
    pressed.state.graph = '1:2';
    pressed.state.objects = [object(0, 40)];
    await pressed.follow();
    assert.deepEqual(pressed.chosen, []);
});

test('a press while the choice of the object loads is the choice', async () => {
    const p = page();
    p.events.emit('object-written', { start: 40, revision: '2' });
    p.state.graph = '1:2';
    p.state.objects = [object(0, 40)];
    let loaded = () => {};
    p.state.loading = new Promise((resolve) => (loaded = resolve));
    const following = p.follow();
    await new Promise((resolve) => setTimeout(resolve));
    p.press();
    loaded();
    await following;
    assert.deepEqual(p.chosen, []);
});
