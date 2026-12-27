// File → New's gallery: every starter as a card with its first page, grouped by category and
// found by search. One click on a card starts a document from it; pointing at a card, or moving
// to it with the keyboard, shows it larger beside the grid with its description. Blank
// document (index.html, the blank starter) stays the grid's first card, whatever the search.
import galleryCss from './starter_gallery.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { button } from '../kit/button';
import { make, setHidden } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import {
    loadStarter,
    previewOf,
    starters,
    type Starter,
    type StarterEntry,
} from './starter_catalogue';

adoptSheet(galleryCss);

const ALL = 'All templates';

/** Folds case and accents, so "cafe" finds "Café menu". */
const fold = (text: string) => text.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase();

/** Each starter's first page, read once. */
const previews = new Map<string, Promise<string>>();
const previewUrl = (id: string) => {
    let url = previews.get(id);
    if (!url) previews.set(id, (url = previewOf(id)));
    return url;
};

// Cards' pages load as they come into view: a first look fetches a screenful.
const showing = new IntersectionObserver((seen) => {
    for (const entry of seen) {
        if (!entry.isIntersecting) continue;
        const page = entry.target as HTMLImageElement;
        showing.unobserve(page);
        void previewUrl(page.dataset.preview!).then((url) => (page.src = url));
    }
});

/** The larger preview beside the grid, with the button that starts its starter. */
function createPreview(start: (starter: StarterEntry) => void) {
    const element = make('aside', 'starter-gallery__preview');
    element.dataset.test = 'new.preview';
    const page = make('img', 'starter-gallery__page');
    page.alt = '';
    const frame = make('div', 'starter-gallery__frame starter-gallery__frame--large');
    frame.append(page);
    const name = make('h3', 'starter-gallery__preview-name');
    const category = make('p', 'starter-gallery__preview-category');
    const description = make('p', 'starter-gallery__preview-description');
    let shown: StarterEntry | null = null;
    const use = button({
        label: 'Use this template',
        variant: 'primary',
        test: 'new.use',
        onClick: () => shown && start(shown),
    });
    element.append(frame, name, category, description, use);
    const show = (starter: StarterEntry | null) => {
        setHidden(element, !starter);
        if (shown === starter) return;
        shown = starter;
        if (!starter) return;
        name.textContent = starter.name;
        category.textContent = starter.category;
        description.textContent = starter.description;
        page.removeAttribute('src');
        void previewUrl(starter.id).then((url) => {
            if (shown === starter) page.src = url;
        });
    };
    return { element, show, shown: () => shown };
}

/** One starter's card: its first page and name. */
function createCard(starter: StarterEntry, show: () => void, start: () => void) {
    const card = make('button', 'starter-gallery__card');
    card.type = 'button';
    card.dataset.test = 'new.starter';
    card.dataset.testKey = starter.id;
    card.title = starter.description;
    const page = make('img', 'starter-gallery__page');
    page.alt = '';
    page.dataset.preview = starter.id;
    const frame = make('span', 'starter-gallery__frame');
    frame.append(page);
    card.append(frame, make('span', 'starter-gallery__name', starter.name));
    card.addEventListener('click', start);
    card.addEventListener('pointerenter', show);
    card.addEventListener('focus', show);
    showing.observe(page);
    return card;
}

/** The categories, in the catalogue's order after all of them; `pick` chooses one. */
function createCategories(entries: StarterEntry[], pick: (category: string) => void) {
    const element = make('nav', 'starter-gallery__categories');
    element.dataset.test = 'new.categories';
    element.setAttribute('aria-label', 'Template categories');
    const tabs = [ALL, ...new Set(entries.map((starter) => starter.category))].map((name) => {
        const tab = make('button', 'starter-gallery__category', name);
        tab.type = 'button';
        tab.dataset.test = 'new.category';
        tab.dataset.testKey = name;
        tab.addEventListener('click', () => pick(name));
        return tab;
    });
    element.append(...tabs);
    const select = (category: string) => {
        for (const tab of tabs)
            tab.setAttribute('aria-pressed', String(tab.dataset.testKey === category));
    };
    return { element, select };
}

/** Search templates: its words, each found in a name, category or description. */
function createSearch(input: () => void) {
    const element = make('label', 'starter-gallery__search');
    prependIcon(element, 'search');
    const field = make('input', 'starter-gallery__search-field');
    field.type = 'search';
    field.placeholder = 'Search templates';
    field.setAttribute('aria-label', 'Search templates');
    field.dataset.test = 'new.search';
    field.addEventListener('input', input);
    element.append(field);
    return { element, field, words: () => fold(field.value).split(/\s+/).filter(Boolean) };
}

/** Starts a document from a starter: one click starts, and a second while its files load does
 * nothing more. */
function starterOpener(open: (starter: Starter) => void) {
    let opening = false;
    return async (starter: StarterEntry) => {
        if (opening) return;
        opening = true;
        try {
            open(await loadStarter(starter));
        } finally {
            opening = false;
        }
    };
}

/** The gallery for the starters after the blank one; `open` copies the chosen starter. Placed
 * after Blank document, it takes that button in as its grid's first card. */
export function createStarterGallery(props: { open(starter: Starter): void }) {
    const root = make('div', 'starter-gallery');
    const grid = make('div', 'starter-gallery__grid');
    const empty = make('p', 'starter-gallery__empty');
    empty.dataset.test = 'new.empty';
    const start = starterOpener(props.open);
    const preview = createPreview((starter) => void start(starter));
    const entries = starters.filter((starter) => starter.id !== 'blank');
    const cards = entries.map((starter) => ({
        starter,
        card: createCard(
            starter,
            () => preview.show(starter),
            () => void start(starter),
        ),
        text: fold(`${starter.name} ${starter.category} ${starter.description}`),
    }));
    let category = ALL;
    const filter = () => {
        const words = search.words();
        for (const { card, starter, text } of cards) {
            const inCategory = category === ALL || starter.category === category;
            setHidden(card, !inCategory || !words.every((word) => text.includes(word)));
        }
        categories.select(category);
        const first = cards.find(({ card }) => !card.hidden)?.starter ?? null;
        const shown = cards.find(({ starter }) => starter === preview.shown());
        if (!first || !shown || shown.card.hidden) preview.show(first);
        setHidden(empty, first !== null);
        empty.textContent = first ? '' : `No template matches “${search.field.value.trim()}”.`;
    };
    const search = createSearch(filter);
    const categories = createCategories(entries, (name) => {
        category = name;
        filter();
    });
    grid.append(...cards.map(({ card }) => card), empty);
    root.append(search.element, categories.element, grid, preview.element);
    queueMicrotask(() => {
        const create = root.previousElementSibling;
        if (create) grid.prepend(create);
        // Each New starts from every template, unsearched.
        root.closest('dialog')?.addEventListener('close', () => {
            search.field.value = '';
            category = ALL;
            preview.show(null);
            filter();
        });
    });
    filter();
    return { root };
}
