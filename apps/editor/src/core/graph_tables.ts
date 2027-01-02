// The publishing graph as read again after an edit: the host sends the tables that changed, and the
// page keeps the others (EDITOR_APP "Reading the publishing graph").
import type { PublishingState } from '../protocol';
import type { Answers } from '../replies';

/** The graph an answer gives: what it sends, and the very tables `held` has of those it names
 * unchanged, so what shows them sees at once that they are. */
export function wholeGraph(
    { publishing, same }: Pick<Answers['publishing-state'], 'publishing' | 'same'>,
    held?: PublishingState,
) {
    if (!publishing || !same?.length || !held) return publishing;
    const tables = same.map((name) => [name, held[name as keyof PublishingState]]);
    return { ...publishing, ...Object.fromEntries(tables) } as PublishingState;
}
