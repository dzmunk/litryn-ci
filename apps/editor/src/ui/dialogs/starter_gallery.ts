// File → New's gallery: every starter as a card with its first page, grouped by category and
// found by search. One click on a card starts a document from it; pointing at a card, or moving
// to it with the keyboard, marks it and shows it larger beside the grid with its description: what
// Enter and the button there make. Blank document stays the grid's first card, whatever the search.
import galleryCss from './starter_gallery.css?text';
import { adoptSheet } from '../kit/adopt_sheet';
import { button } from '../kit/button';
import { make, setHidden } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import { tooltip } from '../kit/tooltip';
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
        label: 'Create document',
        variant: 'primary',
        test: 'new.use',
        onClick: () => shown && start(shown),
    });
    element.append(frame, name, category, description, use);
    const show = (starter: StarterEntry) => {
        if (shown === starter) return;
        shown = starter;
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
    tooltip(card, starter.description);
    const page = make('img', 'starter-gallery__page');
    page.alt = '';
    page.dataset.preview = starter.id;
    const frame = make('span', 'starter-gallery__frame');
    frame.append(page);
    card.append(frame, make('span', 'starter-gallery__name', starter.name));
    card.addEventListener('click', start);
    // With the keyboard on a card, it goes along: Enter makes what is marked.
    card.addEventListener('pointerenter', () =>
        card.parentElement!.contains(document.activeElement)
            ? card.focus({ preventScroll: true })
            : show(),
    );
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

interface GalleryProps {
    /** Copies the chosen template. */
    open(starter: Starter): void;
    /** Makes the blank document. */
    create(): void;
}

/** The cards, Blank document's first, beside the preview of the one that is marked. */
function createCards(props: GalleryProps) {
    const open = starterOpener(props.open);
    const start = (starter: StarterEntry) =>
        starter === blank.starter ? props.create() : void open(starter);
    const preview = createPreview(start);
    const show = (shown: StarterEntry) => {
        preview.show(shown);
        for (const { card, starter } of cards)
            card.setAttribute('aria-current', String(starter === shown));
    };
    const cards = starters.map((starter) => ({
        starter,
        card: createCard(
            starter,
            () => show(starter),
            () => start(starter),
        ),
        text: fold(`${starter.name} ${starter.category} ${starter.description}`),
    }));
    const blank = cards.find(({ starter }) => starter.id === 'blank')!;
    blank.card.dataset.test = 'new.create';
    blank.card.autofocus = true;
    return { blank, templates: cards.filter((entry) => entry !== blank), preview, show };
}

/** The gallery, in the dialog's list (index.html). */
export function createStarterGallery(props: GalleryProps) {
    const root = make('div', 'starter-gallery');
    const grid = make('div', 'starter-gallery__grid');
    const empty = make('p', 'starter-gallery__empty');
    empty.dataset.test = 'new.empty';
    const { blank, templates, preview, show } = createCards(props);
    let category = ALL;
    const filter = () => {
        const words = search.words();
        for (const { card, starter, text } of templates) {
            const inCategory = category === ALL || starter.category === category;
            setHidden(card, !inCategory || !words.every((word) => text.includes(word)));
        }
        categories.select(category);
        // The template shown stays while it matches; else the first match, and with none, or
        // nothing looked for, the blank document.
        const matching = templates.filter(({ card }) => !card.hidden);
        const looking = category !== ALL || words.length > 0;
        if (!matching.some(({ starter }) => starter === preview.shown()))
            show(((looking && matching[0]) || blank).starter);
        setHidden(empty, matching.length > 0);
        empty.textContent = matching.length
            ? ''
            : `No template matches “${search.field.value.trim()}”.`;
    };
    const search = createSearch(filter);
    const pick = (name: string) => {
        category = name;
        filter();
    };
    const categories = createCategories(
        templates.map(({ starter }) => starter),
        pick,
    );
    grid.append(blank.card, ...templates.map(({ card }) => card), empty);
    root.append(search.element, categories.element, grid, preview.element);
    queueMicrotask(() =>
        // Each New starts from every template, unsearched, with the blank document shown.
        root.closest('dialog')?.addEventListener('close', () => {
            search.field.value = '';
            show(blank.starter);
            pick(ALL);
        }),
    );
    filter();
    return { root };
}
