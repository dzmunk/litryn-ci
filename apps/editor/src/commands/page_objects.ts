// The same page selection serves the Object menu, the action bar and canvas keys.
// A Layers part can arrive after the person picked a different row or page.
import { duplicateObject } from '../edits/duplicate_object';
import { deletedKey } from '../edits/geometry';
import type { CanvasObject } from '../edits/object_change';
import { say, shown } from '../messages/say';
import type { PublishingChange, PublishingState } from '../protocol';
import type { Events, ObjectAction } from '../state/events';
import type { ObjectSubject, Subject } from '../state/slices';

interface PageObjects {
    subject(): Subject;
    graph(): PublishingState | null;
    publication(): string;
    page(): string;
    object(key: string): CanvasObject | undefined;
    change(plan: PublishingChange): Promise<boolean>;
    clear(): void;
    remove(rows: readonly string[]): Promise<boolean> | undefined;
    layers(): Promise<{ perform(action: ObjectAction, keys: readonly string[]): Promise<string> }>;
}

async function edit(ports: PageObjects, subject: ObjectSubject, action: 'duplicate' | 'delete') {
    const graph = ports.graph();
    if (!graph || subject !== ports.subject() || subject.publication !== ports.publication())
        return say('editor.not-current');
    let changed;
    if (action === 'delete' && subject.rows) changed = await ports.remove(subject.rows);
    else {
        const object = subject.key && ports.object(subject.key);
        if (!object) return say('publishing.choose-object');
        const change: PublishingChange | string =
            action === 'duplicate'
                ? duplicateObject(graph, object)
                : { kind: 'page-tree', action, ids: [deletedKey(graph, object)] };
        if (typeof change === 'string') return change;
        changed = await ports.change(change);
    }
    if (!changed) return say('publishing.choose-object');
    if (action === 'delete' && ports.subject() === subject) ports.clear();
    return '';
}

async function run(ports: PageObjects, action: ObjectAction | 'duplicate') {
    const subject = ports.subject(),
        graph = ports.graph(),
        page = ports.page();
    if (action === 'duplicate')
        return subject.kind === 'object'
            ? edit(ports, subject, action)
            : say('commands.select-object');
    if (subject.kind !== 'object' && action !== 'isolate') return say('commands.select-object');
    const layers = await ports.layers();
    if (
        !graph ||
        graph !== ports.graph() ||
        subject !== ports.subject() ||
        page !== ports.page() ||
        (subject.kind === 'object' && subject.publication !== ports.publication())
    )
        return say('editor.not-current');
    const keys = subject.kind === 'object' ? (subject.rows ?? [subject.key]) : [];
    return layers.perform(action, keys);
}

export function listenToPageObjects(events: Events, ports: PageObjects) {
    events.on(
        'delete-objects',
        ({ action, done }) =>
            void edit(ports, action, 'delete').then(done, (error) => done(shown(error))),
    );
    events.on(
        'object-action',
        ({ action, done }) => void run(ports, action).then(done, (error) => done(shown(error))),
    );
}
