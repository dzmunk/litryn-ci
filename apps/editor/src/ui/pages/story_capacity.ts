// Whether each story's text fits its frames (PUBLISHING "Canvas, capacity and order"), and whether
// each paginate's text has its pages: the status bar names each overset or unplaced story in every
// workspace, and Advanced publication lists every story with a button choosing its controls. A
// story's overset comes from the page's composition; until it answers, the story is composing. Repeated text from artworks (`@page/use/item`) is read-only.
import { repeatedTextStatus } from '../../edits/header_footer_facts';
import { say } from '../../messages/say';
import type { PublishingState } from '../../protocol';

interface StoryCapacity {
    id: string;
    readonly: boolean;
    unplaced: boolean;
    overset: boolean | null;
}

/** Each story of `graph` (none while it is not current) and each repeated text the page reports
 * in `native`, with whether it fits. */
export function storyCapacity(
    graph: PublishingState | null,
    native: readonly { id: string; overset?: boolean }[] | null | undefined,
): StoryCapacity[] {
    if (!graph) return [];
    const reports = graph.stories.map((story) => ({
        id: story.id,
        readonly: false,
        unplaced: story.firstFrame === null,
        overset: native?.find((item) => item.id === story.id)?.overset ?? null,
    }));
    for (const report of native ?? [])
        if (report.id.startsWith('@') && !reports.some((item) => item.id === report.id))
            reports.push({
                id: report.id,
                readonly: true,
                unplaced: false,
                overset: report.overset ?? null,
            });
    return reports;
}

/** Where the capacity shows: Advanced publication's story list, its button handing a story to
 * `pick`, and Problems' rows for each story that does not fit, its button handing it to `show`
 * (none for a story with no frame). */
interface CapacityLists {
    stories: HTMLElement;
    pick: (story: string) => void;
    show: (story: string) => void;
}

/** The status line's words and the summary for `reports`, written by `text` (an element's id and
 * its text), and the lists of `at`. */
export function showCapacity(
    at: CapacityLists,
    reports: readonly StoryCapacity[],
    current: boolean,
    text: (id: string, value: string) => void,
) {
    at.stories.replaceChildren();
    // Problems' list stands beside the engine's problems (index.html `capacity-problems`).
    at.stories.ownerDocument
        .getElementById('capacity-problems')
        ?.replaceChildren(
            ...reports
                .filter((r) => !r.readonly && (r.unplaced || r.overset))
                .map((r) => problem(r, at.show)),
        );
    text(
        'capacity-status',
        reports
            .filter((r) => r.overset === true || r.unplaced)
            .map((r) => `${r.id}: ${r.unplaced ? 'unplaced' : 'overset'}`)
            .join(' · '),
    );
    const counts = {
        overset: reports.filter((r) => r.overset === true).length,
        unplaced: reports.filter((r) => r.unplaced).length,
    };
    const composing = reports.some((r) => r.overset === null);
    text(
        'publishing-capacity',
        current
            ? say(composing ? 'publishing.capacity-composing' : 'publishing.capacity', counts)
            : '',
    );
    for (const report of reports) at.stories.append(storyRow(report, at.pick));
}

/** A story that does not fit, as Problems lists it (Review): its frame shown and selected, where
 * Properties offers Fit frame to text and Add frames for its text. */
function problem(report: StoryCapacity, show: (story: string) => void) {
    const li = document.createElement('li');
    li.dataset.testKey = report.id;
    const label = document.createElement('span');
    label.textContent = say(
        report.unplaced ? 'publishing.story-unplaced' : 'publishing.story-overset',
        { story: report.id },
    );
    li.append(label);
    if (report.unplaced) return li;
    const select = document.createElement('button');
    select.type = 'button';
    select.dataset.test = 'problems.capacity-show';
    select.textContent = 'Select Frame';
    select.addEventListener('click', () => show(report.id));
    li.append(' ', select);
    return li;
}

function storyRow(report: StoryCapacity, pick: (story: string) => void) {
    const li = document.createElement('li');
    const label = document.createElement('span');
    if (report.readonly) {
        label.textContent = repeatedTextStatus(report);
        li.append(label);
        return li;
    }
    const message = report.unplaced
        ? 'publishing.story-unplaced'
        : report.overset === true
          ? 'publishing.story-overset'
          : report.overset === false
            ? 'publishing.story-fits'
            : 'publishing.story-composing';
    label.textContent = say(message, { story: report.id }) + ' ';
    const select = document.createElement('button');
    select.type = 'button';
    select.textContent = `Select ${report.id} controls`;
    select.addEventListener('click', () => pick(report.id));
    li.append(label, select);
    return li;
}

/** What keeps a paginate's text from its pages, from the session's `flow` (none while it is placed
 * whole): the paragraphs left unplaced, or a paginate that cannot place its text or reached the
 * page limit, named from `graph` when the session says which. */
export function flowStatus(
    flow: { outcome: string; failed: number | null; unplaced: number } | null | undefined,
    graph: PublishingState | null,
) {
    if (!flow) return '';
    if (flow.outcome === 'ready')
        return !flow.unplaced
            ? ''
            : flow.unplaced === 1
              ? say('publishing.unplaced-one')
              : say('publishing.unplaced-many', { count: flow.unplaced });
    const unplaceable = flow.outcome === 'unplaceable';
    if (flow.failed === null)
        return say(unplaceable ? 'publishing.flow-unplaceable' : 'publishing.flow-limit');
    return say(unplaceable ? 'publishing.flow-unplaceable-in' : 'publishing.flow-limit-in', {
        paginate: graph?.flows[flow.failed]?.id ?? '',
    });
}

/** The frame `story`'s text runs out of in `graph`: its thread's last. */
export function lastFrame(graph: PublishingState, story: string) {
    const at = graph.stories.findIndex((s) => s.id === story);
    return graph.frames.filter((f) => f.story === at && f.next === null).at(-1);
}
