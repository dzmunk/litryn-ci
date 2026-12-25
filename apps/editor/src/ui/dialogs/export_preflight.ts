import { producerName } from '../../edits/pages';
import { refusal, say } from '../../messages/say';
import type { PublishingState } from '../../protocol';
import type { Proofed } from '../../replies';

/** Positions in the proof refer to the stories and repeated items of this publication. */
export function presentPreflight(
    list: HTMLElement,
    activeGraph: PublishingState,
    report: NonNullable<Proofed['preflight']>,
    storyName: (id: string) => string,
    select: (target: 'story' | 'decorations', id: string) => void,
) {
    if (
        report.pages !== activeGraph.pages.length ||
        report.flags.length !== activeGraph.stories.length + activeGraph.instances.length
    )
        throw refusal('publishing.export-changed');
    list.replaceChildren();
    const summary = report.pages
        ? say('publishing.preflight', {
              pages: report.pages,
              blocked: report.blocked,
          })
        : say('publishing.preflight-no-pages', { blocked: report.blocked });
    for (const [index, flags] of report.flags.entries()) {
        if (!flags) continue;
        const story = activeGraph.stories[index];
        const instance = activeGraph.instances[index - activeGraph.stories.length];
        const page = instance ? activeGraph.pages[instance.page] : null;
        const item = instance ? activeGraph.furniture[instance.item] : null;
        const row = document.createElement('li'),
            button = document.createElement('button');
        const reasons = ['overset', 'unplaced', 'overfull', 'problems in the document']
            .filter((_, bit) => flags & (1 << bit))
            .join(', ');
        row.textContent = `${story ? storyName(story.id) : `${producerName(activeGraph, page!.id)}/${item!.id}`}: ${reasons}. `;
        button.type = 'button';
        button.textContent = story
            ? `Select ${storyName(story.id)} controls`
            : `Select ${producerName(activeGraph, page!.id)} decorations`;
        button.addEventListener('click', () => {
            if (story) select('story', story.id);
            else select('decorations', page!.id);
        });
        row.append(button);
        list.append(row);
    }
    return summary;
}
