// Both verbs wait on the same load, so a close during the first query follows it.
import { loadPart } from '../state/code_parts';
import type { CommandSpec } from './registry';
import type { PageFindRequest } from './page_find';

let part: Promise<typeof import('./page_find')> | undefined;
const commands = () => (part ??= loadPart(() => import('./page_find')));

export const pageFindSpecs: readonly CommandSpec[] = [
    {
        id: 'find.page',
        label: 'Find on the Page',
        scope: 'application',
        // Typing in the find bar marks the matches; a step or Replace goes to one.
        shows: (arg) => {
            const { step, replace } = arg as PageFindRequest;
            return !!(step || replace);
        },
        run: (context, arg) => commands().then((m) => m.pageFind(context, arg)),
    },
    {
        id: 'find.page-close',
        label: 'Close Find on the Page',
        scope: 'application',
        shows: false,
        run: (context) => commands().then((m) => m.pageFindClose(context)),
    },
];
