// Fitting and replacement are the same operations in Properties and the toolbar.
import { button } from '../kit/button';
import { hooked, make } from '../kit/dom';
import type { UiContext } from '../shell/context';
import { type Build, option, type Spec } from './field_rows';
import { fits } from './fitting_choices';
import { type ImageFacts, sameImage } from './image_facts';

/** The files the engine reads, and those offered as a PNG copy. */
const ACCEPT = [
    ...['image/png', 'image/jpeg', 'image/tiff', 'application/pdf', 'image/svg+xml'],
    ...['image/webp', 'image/gif', 'image/bmp', 'image/avif'],
    ...['.png', '.jpg', '.jpeg', '.tif', '.tiff', '.pdf', '.svg'],
    ...['.webp', '.gif', '.bmp', '.avif'],
].join(',');
const FIT = [{ value: 'none', label: 'None: placed as written' }, ...fits];

export function fitField(b: Pick<Build<ImageFacts>, 'bound' | 'write'>, hook: Omit<Spec, 'label'>) {
    return option(b, 'fit', { label: 'Fit', ...hook }, FIT, (f) => ({ value: f.fit }));
}

// A picker may return after the publication or selection has changed. Its file belongs to the
// image that opened it, by the key and the graph it was read on, whatever was selected or read
// meanwhile: the change waits for what is in flight and is refused only where that key may now
// name another image (commands/pressed.ts).
export function replacement(ui: UiContext, hook: { test: string; file: { test: string } }) {
    const root = make('div');
    let presented: ImageFacts | null = null;
    let input: HTMLInputElement | undefined;
    const replace = button({
        label: 'Replace…',
        test: hook.test,
        title: 'Place another file here, keeping its place and size',
        onClick: () => input?.click(),
    });
    root.append(replace);
    function show(target: ImageFacts) {
        if (sameImage(presented, target)) return;
        presented = target;
        input?.remove();
        const picker = hooked(make('input'), hook.file.test);
        picker.type = 'file';
        picker.accept = ACCEPT;
        picker.hidden = true;
        picker.addEventListener('change', () => {
            const file = picker.files?.[0];
            picker.value = '';
            if (!file) return;
            const { key, document, seen } = target;
            ui.events.emit('image-replace', { key, document, seen, file });
        });
        input = picker;
        root.append(picker);
    }
    return { root, show };
}
