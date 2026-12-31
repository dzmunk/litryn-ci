// How the document stands to the files that hold it (EDITOR_APP "Application and files"): one
// reading for the title, for New and Open, and for leaving the page.
import type { Snapshot } from '../protocol';

/** As the last Save or Download wrote it, as it was made or opened, or holding work no file has. */
export type Standing = 'saved' | 'exported' | 'new' | 'opened' | 'changed';

export function standing(s: Pick<Snapshot, 'saved' | 'exported' | 'untouched'>): Standing {
    if (s.saved) return 'saved';
    return s.exported ? 'exported' : (s.untouched ?? 'changed');
}
