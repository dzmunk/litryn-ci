import type { PublishingChange, PublishingState } from './protocol';
import { say } from './messages/say';

/* Layers › Shapes and artwork › Place on Page: a use of a declared artwork on the page chosen in
 * Pages, drawn where its artwork is drawn, with what it gives each input that has no default
 * (LANGUAGE §3). One Undo step; the placed use's inputs are then the instance inspector's. */
export function placeForm(
    graph: PublishingState,
    artwork: string,
    ports: {
        page: () => string;
        change: (
            change: PublishingChange,
            seen: PublishingState,
            refused: string,
        ) => Promise<string>;
    },
    report: (text: string) => void,
) {
    const form = document.createElement('form');
    form.className = 'layer-source-place';
    const owner = graph.owners.findIndex((o) => o.kind === 'artwork' && o.id === artwork);
    const required = graph.inputs.filter((input) => input.owner === owner && input.required);
    const fields = required.map((input) => {
        const field = document.createElement('input');
        field.dataset.test = 'layers.source-input';
        field.dataset.testKey = input.id;
        field.placeholder = `${input.id}: ${input.text}`;
        field.setAttribute('aria-label', `${input.id} for the placed ${artwork}`);
        field.autocomplete = 'off';
        return field;
    });
    const place = document.createElement('button');
    place.textContent = 'Place on Page';
    place.dataset.test = 'layers.source-place';
    place.title = 'A use of this artwork on the page chosen in Pages';
    form.append(...fields, place);
    form.addEventListener('submit', (event) => {
        event.preventDefault();
        report('');
        const inputs = required
            .map((input, k): [string, string] => [input.id, fields[k]!.value.trim()])
            .filter(([, value]) => value);
        const asked = { kind: 'use-place' as const, artwork, pageId: ports.page(), inputs };
        void ports.change(asked, graph, say('layers.place-refused', { artwork })).then((said) => {
            report(said);
            if (!said) for (const field of fields) field.value = '';
        });
    });
    return form;
}
