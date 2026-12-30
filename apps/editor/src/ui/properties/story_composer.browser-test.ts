import { assert, test } from '../../testing/browser_harness';
import { whyAt } from '../kit/barred';
import { storyComposerControl } from './story_composer';

test('the composer of an earlier story cannot enable the current choice', async (root) => {
    const list = document.createElement('select');
    list.add(new Option('A', 'a'));
    list.add(new Option('B', 'b'));
    const form = document.createElement('form');
    root.append(list, form);
    const calls: string[] = [];
    let release!: () => void;
    let key = '1:8';
    const control = storyComposerControl(form, list, {
        source: () => key,
        ready: () => true,
        async read(story) {
            if (story === 'a') {
                await new Promise<void>((resolve) => (release = resolve));
                return 'paragraph';
            }
            return 'line';
        },
        async change(story, value) {
            calls.push(story + '/' + value);
        },
        refresh() {
            control.show('');
        },
    });
    const field = form.querySelector('select')!;
    const pending = control.request();
    await Promise.resolve();
    list.value = 'b';
    control.show('');
    assert.ok(field.disabled, 'no reading of b');
    assert.ok(whyAt(field), 'and it says so');
    release();
    await pending;
    await control.request();
    assert.equal(field.value, 'line', 'b uses the line composer');
    assert.ok(!field.disabled, 'b read');
    key = '1:9';
    field.dispatchEvent(new Event('change'));
    assert.equal(calls.length, 0, 'older source refused');
    await control.request();
    field.value = 'paragraph';
    field.dispatchEvent(new Event('change'));
    assert.equal(calls.join(), 'b/paragraph', 'just the chosen story');
});
