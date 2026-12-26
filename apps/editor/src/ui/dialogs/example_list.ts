// The Examples dialog's list and File → New's starters, each loaded with its catalogue the
// first time its dialog opens: the catalogues carry their images and fonts, which a first view
// does not need (docs/EDITOR_APP.md, Loading). Starters' files load per starter.
import exampleListCss from './example_list.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { examples, type Example } from './example_catalogue';
import { createStarterGallery } from './starter_gallery';
import type { Starter } from './starter_catalogue';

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

/** File → New's gallery of starters (starter_gallery.ts); `open` copies the chosen one. */
export const createStarterList = createStarterGallery;
