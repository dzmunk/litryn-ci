import { createEvents } from '../../state/events';
import { assert, test } from '../../testing/browser_harness';
import type { UiContext } from '../shell/context';
import type { ImageFacts } from './image_facts';
import { replacement } from './image_fields';

test('a file belongs only to the selection and publication that opened its picker', (root) => {
    const ui = { events: createEvents() } as UiContext;
    const asked: string[] = [];
    ui.events.on('image-replace', ({ key, document, file }) => {
        asked.push([key, document, file.name].join('/'));
    });
    let target = { key: '#1', document: 'd', subject: {}, at: {} } as ImageFacts;
    const replace = replacement(ui, () => target, {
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
    const first = root.querySelector('input')!;
    target = { ...target, subject: { ...target.subject } };
    choose(first);
    replace.show(target);
    const second = root.querySelector('input')!;
    target = { ...target, at: { ...target.at } };
    replace.show(target);
    choose(second);
    assert.equal(asked.length, 0, 'neither obsolete picker requests an edit');
    const active = root.querySelector('input')!;
    choose(active);
    assert.equal(asked.join(','), '#1/d/picture.png', 'the current picker sends its file once');
    assert.equal(active.value, '', 'the same file can be chosen again');
});
