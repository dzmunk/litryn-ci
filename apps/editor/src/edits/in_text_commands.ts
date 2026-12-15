// The commands of the objects in text read on the publication shown (EDITOR_APP "Objects in
// text"), by `story figure`, for the canvas: one map for each reading, so that a new reading
// installs the handles again.
import type { ModelState, TextObject } from '../state/slices';

type Live = { document: string; revision: string; artifact?: { publication: string } | null };

/** A reader of the commands in `textObjects` for the publication `live` shows; undefined while it
 * holds no reading of that publication. */
export function inTextCommands() {
    let held: { objects: readonly TextObject[]; map: ReadonlyMap<string, string> } | null = null;
    return (read: ModelState['textObjects'], live: Live) => {
        if (
            !read ||
            read.key.document !== live.document ||
            read.key.revision !== live.revision ||
            read.key.publication !== (live.artifact?.publication ?? '')
        )
            return undefined;
        if (held?.objects !== read.objects)
            held = {
                objects: read.objects,
                map: new Map(read.objects.map((o) => [`${o.story} ${o.figure}`, o.command])),
            };
        return held.map;
    };
}
