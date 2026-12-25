// Why the pages are not the source's once nothing is in flight: a problem stops the whole document
// (its text is under Problems), or the pages could not be made, as the Problems list says.
import type { Snapshot } from '../protocol';

/** The message saying why `current`'s pages are not current with nothing in flight. */
export function outdated(current: Pick<Snapshot, 'diagnostic' | 'renderStatus'>) {
    if (current.diagnostic) return 'editor.not-current' as const;
    return current.renderStatus === 2
        ? ('editor.needs-memory' as const)
        : ('editor.pages-failed' as const);
}
