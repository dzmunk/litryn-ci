import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import type { ImageFacts } from './image_facts';
import { replacement } from './image_fields';

test('a file goes to the image that opened its picker, by the key and graph it was read on', (root) => {
    const ui = { events: createEvents() } as UiContext;
    const asked: string[] = [];
    ui.events.on('image-replace', ({ key, document, seen, file }) => {
        asked.push(
            [key, document, (seen as unknown as { name: string }).name, file.name].join('/'),
        );
    });
    const read = (name: string) => ({ name }) as unknown as ImageFacts['seen'];
    let target = { key: '#1', document: 'd', subject: {}, at: {}, seen: read('a') } as ImageFacts;
    const replace = replacement(ui, {
        test: 'placement.replace',
        file: { test: 'placement.replace-file' },
    });
    root.append(replace.root);
    replace.show(target);
    const choose = (picker: HTMLInputElement) => {
        const data = new DataTransfer();
        data.items.add(new File(['file'], 'picture.png'));
        picker.files = data.files;
        picker.dispatchEvent(new Event('change'));
    };
    // Chosen once another object was selected and the picture read again: still the file of the
    // image it was opened on, as it was read then.
    const first = root.querySelector('input')!;
    target = { ...target, key: '#2', subject: {}, at: {}, seen: read('b') } as ImageFacts;
    replace.show(target);
    choose(first);
    assert.equal(asked.join(','), '#1/d/a/picture.png', 'the picker opened on #1 replaces #1');
    const second = root.querySelector('input')!;
    assert.ok(second !== first, 'the image shown now has a picker of its own');
    choose(second);
    assert.equal(asked.at(-1), '#2/d/b/picture.png', 'the one opened on #2 replaces #2');
    assert.equal(asked.length, 2, 'each picker sends its file once');
    assert.equal(second.value, '', 'the same file can be chosen again');
});
