// Whether each story's text fits its frames (PUBLISHING "Canvas, capacity and order"), and whether
// each paginate's text has its pages: the status bar names each overset or unplaced story in every
// workspace, and Advanced publication lists every story with a button choosing its controls. A
// story's overset comes from the page's composition; until it answers, the story is composing.
// Repeated text from artworks (`@page/use/item`) is read-only.
import './story_capacity.css';
import { objectKey } from '../../edits/geometry';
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
    // Problems' list stands beside the engine's problems (index.html `capacity-problems`).
    const problems = at.stories.ownerDocument.getElementById('capacity-problems');
    if (problems)
        keepRows(
            problems,
            reports,
            (r) => !r.readonly && (r.unplaced || !!r.overset),
            (r) => problem(r, at.show),
            (r) =>
                say(
                    r.unplaced
                        ? 'publishing.story-unplaced'
                        : r.overset
                          ? 'publishing.story-overset'
                          : 'publishing.story-composing',
                    { story: r.id },
                ),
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
    keepRows(
        at.stories,
        reports,
        () => true,
        (r) => storyRow(r, at.pick),
        storyWords,
    );
}

/** The rows of the `reports` that `listed` takes, in `list`: each made once by `make`, its label
 * (the row's first child) saying what `words` says of its report. A story's row stays the same
 * element while it is listed, so a press on its button never lands on a row rebuilt or gone under
 * it. A story composed again, its overset not yet known, keeps its row where it stood, marked as
 * being read (`aria-busy`, muted) and claiming neither fits nor overset until the page answers. */
function keepRows(
    list: HTMLElement,
    reports: readonly StoryCapacity[],
    listed: (report: StoryCapacity) => boolean,
    make: (report: StoryCapacity) => HTMLElement,
    words: (report: StoryCapacity) => string,
) {
    const held = new Map(
        [...list.children].map((row) => [(row as HTMLElement).dataset.story, row as HTMLElement]),
    );
    const wanted = reports.flatMap((r) => {
        // What the row holds: a button or none (an unplaced story, a repeated text).
        const shape = `${r.readonly}:${r.unplaced}`;
        const reading = r.overset === null && !r.unplaced;
        let row = held.get(r.id);
        if (!listed(r) && !(row && reading)) return [];
        if (row?.dataset.shape !== shape) {
            row = make(r);
            Object.assign(row.dataset, { story: r.id, shape });
        }
        (row.children[0] as HTMLElement).textContent = words(r);
        if (reading) row.setAttribute('aria-busy', 'true');
        else row.removeAttribute('aria-busy');
        return [row];
    });
    if (
        wanted.length !== list.children.length ||
        wanted.some((row, at) => list.children[at] !== row)
    )
        list.replaceChildren(...wanted);
}

/** A story that does not fit, as Problems lists it (Review): its frame shown and selected, where
 * Properties offers Fit frame to text and Add frames for its text. */
function problem(report: StoryCapacity, show: (story: string) => void) {
    const li = document.createElement('li');
    li.dataset.testKey = report.id;
    li.append(document.createElement('span'));
    if (report.unplaced) return li;
    const select = document.createElement('button');
    select.type = 'button';
    select.dataset.test = 'problems.capacity-show';
    select.textContent = 'Select Frame';
    select.addEventListener('click', () => show(report.id));
    li.append(' ', select);
    return li;
}

/** A story's row in Advanced publication: its label, and a button choosing its controls (none for
 * a repeated text). */
function storyRow(report: StoryCapacity, pick: (story: string) => void) {
    const li = document.createElement('li');
    const label = document.createElement('span');
    li.append(label);
    if (report.readonly) return li;
    const select = document.createElement('button');
    select.type = 'button';
    select.textContent = `Select ${report.id} controls`;
    select.addEventListener('click', () => pick(report.id));
    li.append(select);
    return li;
}

function storyWords(report: StoryCapacity) {
    if (report.readonly) return repeatedTextStatus(report);
    const message = report.unplaced
        ? 'publishing.story-unplaced'
        : report.overset === true
          ? 'publishing.story-overset'
          : report.overset === false
            ? 'publishing.story-fits'
            : 'publishing.story-composing';
    return say(message, { story: report.id }) + ' ';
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

/** The key of the frame `story`'s text runs out of in `graph`: its thread's last. */
export function lastFrame(graph: PublishingState, story: string) {
    const at = graph.stories.findIndex((s) => s.id === story);
    const frame = graph.frames.filter((f) => f.story === at && f.next === null).at(-1);
    return frame && objectKey(frame);
}
