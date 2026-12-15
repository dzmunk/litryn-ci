// The Examples dialog's list and File → New's starters, each loaded with its catalogue the
// first time its dialog opens: the catalogues carry their images and fonts, which a first view
// does not need (docs/EDITOR_APP.md, Loading).
import exampleListCss from './example_list.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { examples, type Example } from './example_catalogue';
import { starters, type Starter } from './starter_catalogue';

adoptSheet(exampleListCss);

export type { Example, Starter };

// Each list is the items its dialog's list element (in index.html) holds.

/** One button per example, with what to try; `open` opens the chosen one. */
export function createExampleList(props: { open(example: Example): void }) {
    const root = document.createDocumentFragment();
    for (const example of examples) {
        const article = document.createElement('article'),
            button = document.createElement('button'),
            description = document.createElement('p');
        button.textContent = example.name;
        button.dataset.test = 'examples.open';
        description.textContent = 'Try this: ' + example.tryThis;
        button.addEventListener('click', () => props.open(example));
        article.append(button, description);
        root.append(article);
    }
    return { root };
}

/** One button per starter, with its description; `open` copies the chosen one. */
export function createStarterList(props: { open(starter: Starter): void }) {
    const root = document.createDocumentFragment();
    for (const starter of starters) {
        const button = document.createElement('button'),
            description = document.createElement('p');
        button.className = 'kit-button';
        button.textContent = starter.name;
        button.dataset.starter = starter.id;
        button.dataset.test = 'new.starter';
        description.textContent = starter.description;
        button.addEventListener('click', () => props.open(starter));
        root.append(button, description);
    }
    return { root };
}
