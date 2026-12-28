// Properties' frame (the workspace design's Properties): its header names the subject's kind and
// where it is, Find a property filters the sections and their rows by label, and its sections
// are those of the entries that apply to the subject, in the order properties_sections lists them.
// A section's open state is remembered per kind of subject (the workspace's `collapsed`).
import './publishing.css';
import './properties_frame.css';
import { make } from '../kit/dom';
import { prependIcon } from '../kit/icons';
import { type KitSection, sectionsIn } from '../kit/section';
import { type UiContext, runCommand } from '../shell/context';
import {
    type FrameHeader,
    type PropertiesScope,
    frameHeader,
    matchesFind,
    sameHeader,
} from './frame_facts';

/** A component Properties holds, with the scopes whose subjects it applies to. */
type PropertiesComponent = { readonly root: HTMLElement; destroy(): void };
interface PropertiesEntry {
    scopes: readonly PropertiesScope[];
    component: PropertiesComponent;
}

interface PropertiesFrame {
    /** The kind, where, and Find a property. */
    readonly header: HTMLElement;
    /** The sections. */
    readonly root: HTMLElement;
    destroy(): void;
}

/** The key a section's open state is remembered under: the subject's kind and its title. */
const sectionKey = (kind: string, section: KitSection) => `${kind}:${section.heading}`;

/** The icon before each kind's name; another kind takes the frame's. */
const KIND_ICONS: Readonly<Record<string, string>> = {
    Text: 'text',
    'Text frame': 'frame',
    Image: 'image',
    Rectangle: 'rect',
    Ellipse: 'ellipse',
    Line: 'line',
    Group: 'group',
    Table: 'table',
    Page: 'page',
    Document: 'pages',
};

function frameHead() {
    const header = make('header', 'properties-frame__header');
    const subject = make('div', 'properties-frame__subject');
    const icon = make('span', 'properties-frame__icon');
    icon.setAttribute('aria-hidden', 'true');
    const kind = make('strong', 'properties-frame__kind');
    kind.dataset.test = 'properties.title';
    const where = make('span', 'properties-frame__where');
    where.dataset.test = 'properties.summary';
    where.setAttribute('role', 'status');
    const find = make('input', 'properties-frame__find');
    find.type = 'search';
    find.placeholder = 'Find a property';
    find.setAttribute('aria-label', 'Find a property');
    find.dataset.test = 'properties.find';
    const finder = make('label', 'properties-frame__finder');
    prependIcon(finder, 'search');
    finder.append(find);
    subject.append(icon, kind, where, finder);
    header.append(subject);
    return { header, icon, kind, where, find };
}

/** The kind's name and icon, written only when the kind changes. */
function showKind(head: ReturnType<typeof frameHead>, kind: string) {
    if (head.kind.textContent === kind) return;
    head.kind.textContent = kind;
    head.icon.replaceChildren();
    prependIcon(head.icon, KIND_ICONS[kind] ?? 'frame');
}

/** A row's label: a field's label, else its own text without a list's choices. */
function rowLabel(row: HTMLElement) {
    const labels = [...row.querySelectorAll('label, .properties__label')];
    if (labels.length) return labels.map((label) => label.textContent ?? '').join(' ');
    return [...row.childNodes]
        .filter((node) => !(node instanceof HTMLSelectElement))
        .map((node) => node.textContent ?? '')
        .join(' ');
}

/** Shows the sections and rows that answer Find; a section whose title answers shows whole. */
function filter(sections: KitSection[], find: string) {
    for (const section of sections) {
        const whole = !find || matchesFind(section.heading, find);
        let any = whole;
        for (const row of section.body.children) {
            if (!(row instanceof HTMLElement) || row.getAttribute('role') === 'alert') continue;
            const shown = whole || matchesFind(rowLabel(row), find);
            row.toggleAttribute('data-filtered', !shown);
            any ||= shown;
        }
        section.toggleAttribute('data-filtered', !any);
        // A filtered section opens on what it found; clearing Find restores the remembered state.
        if (find && any) section.expanded = true;
    }
}

/** A component that loads when its scope's subject is first shown (docs/EDITOR_APP.md,
 * Loading): its root stands in the frame at once, and the component's own root goes in it when
 * loaded, with a `kit-section-loaded` event so the frame restores its sections. Nothing is shown
 * before the shell is (index.html's `data-starting`): until then the page is the subject, whatever
 * the document opens at. */
export function lazyComponent(load: () => Promise<PropertiesComponent>): PropertiesComponent {
    const root = make('div', 'properties-frame__part'),
        shell = document.documentElement;
    let loaded: PropertiesComponent | null = null,
        started = false,
        gone = false;
    // A part that could not load is loaded again the next time its sections show.
    const watch = new MutationObserver((_, observer) => {
        if (root.hidden || started || shell.hasAttribute('data-starting')) return;
        started = true;
        void load().then(
            (component) => {
                observer.disconnect();
                if (gone) return component.destroy();
                loaded = component;
                root.append(component.root);
                root.dispatchEvent(new Event('kit-section-loaded', { bubbles: true }));
            },
            () => void (started = false),
        );
    });
    watch.observe(root, { attributes: true, attributeFilter: ['hidden'] });
    watch.observe(shell, { attributes: true, attributeFilter: ['data-starting'] });
    root.hidden = true;
    return {
        root,
        destroy() {
            gone = true;
            loaded?.destroy();
        },
    };
}

export function createPropertiesFrame(
    ui: UiContext,
    entries: readonly PropertiesEntry[],
): PropertiesFrame {
    const head = frameHead();
    const root = make('div', 'properties-frame');
    root.append(...entries.map((entry) => entry.component.root));
    let shown: FrameHeader = frameHeader(ui.store.get());
    const visible = () =>
        entries
            .filter((entry) => !entry.component.root.hidden)
            .flatMap((entry) => sectionsIn(entry.component.root));
    // Each visible section opens as it was last left for this kind of subject.
    const restore = () => {
        const toggled = ui.store.get().workspace.toggled;
        for (const section of visible())
            section.expanded = toggled.includes(sectionKey(shown.kind, section)) !== section.opens;
    };
    const apply = () => {
        const find = head.find.value.trim();
        if (!find) restore();
        filter(visible(), find);
    };
    const showHeader = (next: FrameHeader) => {
        shown = next;
        showKind(head, next.kind);
        if (head.where.textContent !== next.where) head.where.textContent = next.where;
        for (const entry of entries)
            entry.component.root.hidden = !entry.scopes.includes(next.scope);
        apply();
    };
    head.find.addEventListener('input', apply);
    head.find.addEventListener('keydown', (event) => {
        if (event.key !== 'Escape' || !head.find.value) return;
        event.stopPropagation();
        head.find.value = '';
        apply();
    });
    root.addEventListener('kit-section-loaded', apply);
    root.addEventListener('kit-section-toggle', (event) => {
        const section = event.target as KitSection;
        if (head.find.value) return;
        runCommand(ui, 'properties.section', {
            key: sectionKey(shown.kind, section),
            open: section.expanded,
            opens: section.opens,
        });
    });
    const unwatch = ui.store.watch(frameHeader, showHeader, sameHeader);
    showHeader(shown);
    return {
        header: head.header,
        root,
        destroy() {
            unwatch();
            for (const entry of entries) entry.component.destroy();
        },
    };
}
