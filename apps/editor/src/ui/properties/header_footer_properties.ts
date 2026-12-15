// Properties' Header and footer section with nothing selected (LANGUAGE "Headers and footers"):
// the document's header and footer, or the current page's paginate's or page's own. The section
// stands closed in the first view; its fields are a part of their own (header_footer_body.ts),
// loaded when it is first opened, by its header, its remembered state or Find, or when Insert ›
// Header or Footer asks for its field.
import { make } from '../kit/dom';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { loadPart } from '../../state/code_parts';
import type { EditorState } from '../../state/slices';
import type { MarginField } from '../../edits/header_footer_facts';
import { headerFooterRows } from './header_footer_labels';

type Body = { edit(name: MarginField): void; destroy(): void };

/** Whether the shown document has a header and footer to read: its publishing read and sound. */
const readable = (state: EditorState) => {
    const read = state.model.publishing;
    return !!read && read.key.document === state.session.document && read.graph.outcome === 0;
};

export function createHeaderFooterProperties(ui: UiContext) {
    const section = panelSection({
        title: 'Header and footer',
        test: 'properties.header-footer',
        expanded: false,
    });
    const root = make('div', 'properties');
    root.append(section);
    // Find reads the rows' labels before the fields load: one it lands on opens the section,
    // which loads them.
    section.body.append(
        ...headerFooterRows().map(({ row: field, label }) => {
            const row = make('div');
            row.dataset.findRow = field;
            row.hidden = true;
            row.append(make('span', 'properties__label', label));
            return row;
        }),
    );
    let body: Promise<Body> | null = null;
    let gone = false;
    const load = () =>
        (body ??= loadPart(() => import('./header_footer_body')).then((m) => {
            const made = m.fillHeaderFooter(ui, section);
            if (gone) made.destroy();
            section.dispatchEvent(new Event('kit-section-loaded', { bubbles: true }));
            return made;
        }));
    const opened = new MutationObserver(() => {
        if (!section.body.hidden) void load();
    });
    opened.observe(section.body, { attributes: true, attributeFilter: ['hidden'] });
    // Insert › Header or Footer opens the section as its header would, which the frame remembers.
    const off = ui.events.on('edit-margin-text', (name) => {
        if (!section.expanded) {
            section.expanded = true;
            section.dispatchEvent(new Event('kit-section-toggle', { bubbles: true }));
        }
        void load().then((made) => made.edit(name));
    });
    // Until its fields load, the section stands only where a document has one to show.
    const unwatch = ui.store.watch(readable, (shown) => {
        if (!body) section.hidden = !shown;
    });
    return {
        root,
        destroy() {
            gone = true;
            opened.disconnect();
            off();
            unwatch();
            void body?.then((made) => made.destroy());
        },
    };
}
