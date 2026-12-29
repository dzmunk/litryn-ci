// What holds an export back, as the Export dialog lists it (OUTPUT "Preflight and proof"): each story
// and repeated text with no room, and that the document has problems, which an export asks about.
import { producerName } from '../../edits/pages';
import { say } from '../../messages/say';
import type { PublishingState } from '../../protocol';
import { unfittingRow, type StoryCapacity } from '../pages/story_capacity';

/** What a row's button does: shows a story's last frame, or opens a page's decorations. */
interface HeldBackActions {
    story(id: string): void;
    decorations(page: string): void;
}

/** The words of repeated text that has no room, and the button that opens its page's decorations. */
function repeatedRow(graph: PublishingState, index: number, flags: number, act: HeldBackActions) {
    const instance = graph.instances[index]!,
        page = graph.pages[instance.page]!,
        name = producerName(graph, page.id);
    const row = document.createElement('li'),
        button = document.createElement('button');
    const reasons = ['overset', 'unplaced'].filter((_, bit) => flags & (1 << bit)).join(', ');
    row.textContent = `${name}/${graph.furniture[instance.item]!.id}: ${reasons}. `;
    button.type = 'button';
    button.className = 'kit-button';
    button.textContent = `Select ${name} decorations`;
    button.addEventListener('click', () => act.decorations(page.id));
    row.append(button);
    return row;
}

/** A row for each of `flags`, preflight's word for each story and then each repeated text: 1 for
 * overset, 2 for unplaced, and 4 on the first story for a document with problems. */
export function heldBack(graph: PublishingState, flags: readonly number[], act: HeldBackActions) {
    return flags.flatMap((flag, index) => {
        const story = graph.stories[index];
        if (!flag) return [];
        if (!story) return [repeatedRow(graph, index - graph.stories.length, flag, act)];
        const report = {
            id: story.id,
            readonly: false,
            overset: !!(flag & 1),
            unplaced: !!(flag & 2),
        };
        const rows = flag & 3 ? [unfittingRow(report, act.story)] : [];
        if (flag & 4) {
            const problems = document.createElement('li');
            problems.textContent = say('publishing.export-asks');
            rows.push(problems);
        }
        return rows;
    });
}

/** The word preflight would give each story of `graph`, by what the pages say of its room. */
export function noRoom(graph: PublishingState, capacity: readonly StoryCapacity[]) {
    const flags = new Map(
        capacity.map((story) => [story.id, (story.overset ? 1 : 0) | (story.unplaced ? 2 : 0)]),
    );
    return graph.stories.map(({ id }) => flags.get(id) ?? 0);
}
