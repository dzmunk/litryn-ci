import type { PublishingChange, PublishingState } from './protocol';
import { say } from './messages/say';

/* Layers › Shapes and artwork › Place on Page: a use of a declared artwork on the page chosen in
 * Pages, drawn where its artwork is drawn, with what it gives each input that has no default
 * (LANGUAGE §3). One Undo step; the placed use's inputs are then the instance inspector's. */
export function placeForm(
    graph: PublishingState,
    artwork: string,
    ports: { page: () => string; change: (change: PublishingChange) => Promise<boolean> },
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
        void ports
            .change({ kind: 'use-place', artwork, pageId: ports.page(), inputs })
            .then((placed) => {
                if (!placed) report(say('layers.place-refused', { artwork }));
                else for (const field of fields) field.value = '';
            });
    });
    return form;
}
