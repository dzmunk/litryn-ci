// A collapsible section: its header button toggles the body (aria-expanded) and tells its
// container with a bubbling `kit-section-toggle` event.
import './section.css';
import { type Hooked, hooked, make, uid } from './dom';
import { prependIcon } from './icons';

export type KitSection = HTMLElement & {
    body: HTMLElement;
    /** Its title, as the head shows it. */
    heading: string;
    expanded: boolean;
    /** Values written here rather than inherited: the count after the title, hidden at 0. */
    setOverrides(count: number): void;
};

function sectionHead(title: string) {
    const head = make('button', 'kit-section__head');
    head.type = 'button';
    prependIcon(head, 'chevron-down');
    head.append(make('span', 'kit-section__title', title));
    const count = make('span', 'kit-section__count');
    head.append(count);
    return { head, count };
}

export function panelSection(
    options: Hooked & { title: string; expanded?: boolean; overrides?: number },
): KitSection {
    const section = hooked(make('section', 'kit-section'), options.test) as KitSection;
    const { head, count } = sectionHead(options.title);
    const body = make('div', 'kit-section__body');
    body.id = uid('section');
    head.setAttribute('aria-controls', body.id);
    section.append(head, body);
    section.body = body;
    section.heading = options.title;
    Object.defineProperty(section, 'expanded', {
        get: () => head.getAttribute('aria-expanded') === 'true',
        set: (value: boolean) => {
            head.setAttribute('aria-expanded', String(value));
            body.hidden = !value;
        },
    });
    section.expanded = options.expanded ?? true;
    head.addEventListener('click', () => {
        section.expanded = !section.expanded;
        section.dispatchEvent(new Event('kit-section-toggle', { bubbles: true }));
    });
    section.setOverrides = (n) => {
        count.textContent = n ? String(n) : '';
        count.hidden = !n;
        count.title = n ? `${n} written here` : '';
        section.dataset.overrides = String(n);
    };
    section.setOverrides(options.overrides ?? 0);
    return section;
}

/** The sections inside a container, in document order. */
export const sectionsIn = (container: HTMLElement) =>
    [...container.querySelectorAll<HTMLElement>('.kit-section')] as KitSection[];
