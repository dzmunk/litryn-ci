import { assert, test } from '../../testing/browser_harness';
import { pressedPointer } from './pointer';

/** A page frame in `root`: its own document. */
function page(root: HTMLElement) {
    const frame = document.createElement('iframe');
    root.append(frame);
    return frame.contentDocument!;
}

/** The pointer event `type` of `pointerId` on `on`, with `buttons` down. */
const event = (on: Document, type: string, buttons: number, pointerId = 7) =>
    on.documentElement.dispatchEvent(
        new on.defaultView!.PointerEvent(type, {
            bubbles: true,
            buttons,
            pointerId,
            isPrimary: pointerId === 7,
        }),
    );

/** A press on `on`, told to `pointer` as the page tells it. */
function press(pointer: ReturnType<typeof pressedPointer>, on: Document) {
    on.addEventListener('pointerdown', (e) => pointer.pressed(e), { capture: true, once: true });
    event(on, 'pointerdown', 1);
}

const turn = () => new Promise((resolve) => setTimeout(resolve));

test('what a press opens beside the page waits until its pointer is up', async (root) => {
    const pointer = pressedPointer(),
        on = page(root);
    const done: string[] = [];
    const act = (name: string) => pointer.whenUp(() => done.push(name));
    act('with none down');
    assert.equal(done.join(), 'with none down', 'at once');
    press(pointer, on);
    act('released');
    event(on, 'pointermove', 1);
    event(on, 'pointerup', 0, 8);
    await turn();
    assert.equal(done.length, 1, 'held down, and another pointer comes up');
    on.addEventListener('pointerup', () => done.push('what it pressed hears it'));
    event(on, 'pointerup', 0);
    await turn();
    assert.equal(done.slice(1).join(), 'what it pressed hears it,released', 'then it is run, once');
    act('after');
    assert.equal(done.at(-1), 'after', 'at once again');
});

test('a pressed pointer is heard around the page, on the page shown since and by its moves', async (root) => {
    const pointer = pressedPointer(),
        on = page(root);
    const done: string[] = [];
    const comesUp = async (name: string, how: () => void) => {
        press(pointer, on);
        pointer.whenUp(() => done.push(name));
        await turn();
        assert.equal(done.includes(name), false, `${name}: it waits`);
        how();
        await turn();
        assert.equal(done.at(-1), name, name);
    };
    await comesUp('around the frame', () => event(document, 'pointerup', 0));
    await comesUp('taken away', () => event(on, 'pointercancel', 0));
    await comesUp('on the page shown since', () => {
        const fresh = page(root);
        pointer.follow(fresh);
        event(fresh, 'pointerup', 0);
    });
    await comesUp('unheard, then moved', () => event(on, 'pointermove', 0));
    await comesUp('unheard, then pressed again', () => {
        press(pointer, on);
        event(on, 'pointerup', 0);
    });
});
