// The page's Decorations section in Properties (LANGUAGE §7): which artworks the page paints
// before its content (its own list, or its paginate's for a page a paginate makes), and what
// changes them, each one checked edit and one Undo step (`page.decorate`). Those controls
// (decoration_fields.ts) load when the document shown has an artwork; one that has none says what
// an artwork is and offers the page's header and footer.
import { button } from '../kit/button';
import { make } from '../kit/dom';
import type { DropdownChoice as Choice } from '../kit/dropdown';
import { type KitSection, panelSection } from '../kit/section';
import {
    artworkFrames,
    artworksOf,
    decorationOwnerOf,
    decorationsOf,
    decorationsText,
} from '../../edits/decorations';
import { heldPart, loadPart } from '../../state/code_parts';
import type { EditorState } from '../../state/slices';
import { buttonRow, type Commit, marked, type Refusal, refusal } from './field_commit';

/** What the section shows for the selected page. */
export interface DecorationFacts {
    document: string;
    page: string;
    said: string;
    artworks: string[];
    /** Each artwork's text frames, by id (`*` its first with none). */
    frames: Record<string, Choice[]>;
    /** Its own list of decorations, or its paginate's; null when written by page. */
    current: string[] | null;
    /** A page you designed: a copy can be detached into it. */
    designed: boolean;
}

export function decorationFacts(state: EditorState): DecorationFacts | null {
    const read = state.model.publishing;
    const graph = read?.graph;
    if (!read || read.key.document !== state.session.document || graph?.outcome !== 0) return null;
    const page = graph.pages.find((p) => p.id === state.selection.page);
    if (!page) return null;
    const artworks = artworksOf(graph);
    return {
        document: read.key.document,
        page: page.id,
        said: decorationsText(graph, page.id),
        artworks,
        frames: Object.fromEntries(artworks.map((a) => [a, artworkFrames(graph, a)])),
        current: decorationsOf(graph, decorationOwnerOf(graph, page.id)),
        designed: page.flow === null,
    };
}

/** What the section offers while the document has no artwork: what one is, and the page's header
 * and footer, each written at once with the caret in it (Insert › Header, Insert › Footer). */
function noArtwork(commit: Commit, error: Refusal) {
    const box = make('div');
    box.dataset.test = 'decoration.none';
    const note = make(
        'p',
        'properties__note',
        'No artwork in this document. An artwork is a design painted on pages, such as a border or a logo: draw one on a page, then make it an artwork in Source. For a running header or footer:',
    );
    const go = (b: HTMLButtonElement, command: string) =>
        marked(b, (self) => commit(self, command, undefined, error));
    box.append(
        note,
        buttonRow(
            go(button({ label: 'Header', test: 'decoration.header' }), 'insert.header'),
            go(button({ label: 'Footer', test: 'decoration.footer' }), 'insert.footer'),
        ),
    );
    return box;
}

/** The Decorations section; `show` follows the selected page, `open` brings it into view. */
export function decorationsSection(commit: Commit) {
    const section: KitSection = panelSection({
        title: 'Decorations',
        test: 'properties.decorations',
    });
    let facts: DecorationFacts | null = null;
    const said = make('p', 'properties__note');
    said.dataset.test = 'decoration.current';
    const line = make('p');
    line.dataset.test = 'decoration.error';
    const error = refusal(line);
    const none = noArtwork(commit, error);
    section.body.append(said, none, line);
    let fields: ReturnType<typeof import('./decoration_fields').decorationFields> | null = null;
    const load = heldPart(async () => {
        const part = await loadPart(() => import('./decoration_fields'));
        fields = part.decorationFields(commit, error, none);
        if (facts) fields.show(facts);
        section.dispatchEvent(new Event('kit-section-loaded', { bubbles: true }));
        return fields;
    });
    return {
        section,
        show(next: DecorationFacts | null) {
            facts = next;
            section.hidden = !next;
            if (!next) return;
            said.textContent = next.said;
            // A document with no artwork has nothing to add here: it says what would, and offers
            // the header and footer a writer looks for here.
            none.hidden = next.artworks.length > 0;
            if (fields) fields.show(next);
            else if (next.artworks.length) void load();
        },
        /** Page › Decorations…: opened, in view, its artwork choice focused. */
        open() {
            section.expanded = true;
            section.scrollIntoView({ block: 'nearest' });
            if (facts?.artworks.length) void load().then((shown) => shown.focus());
        },
    };
}
