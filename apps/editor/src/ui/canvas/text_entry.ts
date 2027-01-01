// Going into an object's text from its handle (Enter, a double click) or from Properties' Add Label:
// a frame's, or a line's label, written first where the line has none.
import type { KeyedChange } from '../../commands/object_actions';
import { objectKey } from '../../edits/geometry';
import { labelOf } from '../../edits/line_way';
import type { CanvasFrame, CanvasObject } from '../../edits/object_change';
import { shown } from '../../messages/say';
import type { PublishingState } from '../../protocol';
import type { Events } from '../../state/events';

/** What it needs of the page: its graph, read at the source shown (`read`), that source's key, a
 * change by its key, which gives why it was refused, and the caret put into a frame's text. */
interface Page {
    graph(): PublishingState | null;
    read(): Promise<void>;
    source(): string;
    change(asked: KeyedChange): Promise<string>;
    enter(frame: CanvasFrame, source: string): Promise<void>;
    say(why: string): void;
}

export function textEntry(events: Events, page: Page) {
    const lineAt = (key: string) => page.graph()?.graphics.find((g) => objectKey(g) === key);
    const label = (key: string) => {
        const line = lineAt(key);
        return line && labelOf(page.graph()!, line);
    };
    /** Enters `object`'s text, its handle drawn for the source `captured`. */
    const enter = async (object: CanvasObject, captured: string) => {
        if ('story' in object) return page.enter(object, captured);
        const key = objectKey(object);
        if (!label(key)) {
            const asked = {
                kind: 'page-tree',
                action: 'set',
                field: 'label',
                value: true,
            } as const;
            const why = await page.change({ asked: { ...asked, ids: [key] }, seen: page.graph() });
            if (why) return page.say(why);
        }
        try {
            await page.read();
        } catch (error) {
            return page.say(shown(error));
        }
        const frame = label(key);
        if (frame) await page.enter(frame, page.source());
    };
    events.on('label-line', (key) => {
        const line = lineAt(key);
        if (line) void enter(line, page.source());
    });
    return enter;
}
