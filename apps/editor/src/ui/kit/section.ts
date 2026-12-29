// A collapsible section: its header button toggles the body (aria-expanded) and tells its
// container with a bubbling `kit-section-toggle` event. A section for an effect that is on or off
// (a drop cap, a stroke, a rule above) has an Enabled switch at the end of its header; while off,
// its fields stay to be set but are shown dimmed.
import './section.css';
import type { Pressed } from './button';
import { type Hooked, flag, hooked, make, uid } from './dom';
import { prependIcon } from './icons';
import { type KitSwitch, switchControl } from './switch';
import { tooltip } from './tooltip';

export type KitSection = HTMLElement & {
    body: HTMLElement;
    /** Its title, as the head shows it. */
    heading: string;
    expanded: boolean;
    /** Whether it opens until the person closes it. */
    readonly opens: boolean;
    /** Values written here rather than inherited: the count after the title, hidden at 0. */
    setOverrides(count: number): void;
    /** The Enabled switch, for a section given `enabled`. */
    enabled?: KitSwitch;
};
type SectionOptions = Hooked & {
    title: string;
    expanded?: boolean;
    overrides?: number;
    /** An Enabled switch in the header, in this state; mixed for a selection partly on. */
    enabled?: Pressed;
    enabledTest?: string;
    onEnabled?: (on: boolean) => void;
};

/** The header's Enabled switch: it dims the body while off. */
function enabledSwitch(section: KitSection, options: SectionOptions) {
    const s = switchControl({
        label: `${options.title} enabled`,
        checked: options.enabled,
        test: options.enabledTest,
        onChange: (on) => options.onEnabled?.(on),
    });
    s.classList.add('kit-section__enabled');
    // The header names the section: its switch says only Enabled, before its track, and keeps
    // its whole name for assistive technology (aria-label).
    const label = s.querySelector<HTMLElement>('.kit-switch__label')!;
    label.textContent = 'Enabled';
    label.className = 'kit-section__enabled-label';
    label.setAttribute('aria-hidden', 'true');
    s.prepend(label);
    const checked = Object.getOwnPropertyDescriptor(s, 'checked')!;
    Object.defineProperty(s, 'checked', {
        get: checked.get,
        set: (value: Pressed) => {
            checked.set!(value);
            flag(section, 'off', value === false);
        },
    });
    s.checked = options.enabled ?? false;
    return s;
}

function sectionHead(title: string) {
    const head = make('button', 'kit-section__head');
    head.type = 'button';
    prependIcon(head, 'chevron-down');
    head.append(make('span', 'kit-section__title', title));
    const count = make('span', 'kit-section__count');
    head.append(count);
    return { head, count };
}

export function panelSection(options: SectionOptions): KitSection {
    const section = hooked(make('section', 'kit-section'), options.test) as KitSection;
    const { head, count } = sectionHead(options.title);
    const body = make('div', 'kit-section__body');
    body.id = uid('section');
    head.setAttribute('aria-controls', body.id);
    if (options.enabled === undefined) section.append(head, body);
    else {
        // The switch beside the header button, never inside it: one control, one name.
        const bar = make('div', 'kit-section__bar');
        section.enabled = enabledSwitch(section, options);
        bar.append(head, section.enabled);
        section.append(bar, body);
    }
    section.body = body;
    section.heading = options.title;
    Object.defineProperty(section, 'expanded', {
        get: () => head.getAttribute('aria-expanded') === 'true',
        set: (value: boolean) => {
            head.setAttribute('aria-expanded', String(value));
            body.hidden = !value;
        },
    });
    Object.defineProperty(section, 'opens', { value: options.expanded ?? true });
    section.expanded = section.opens;
    head.addEventListener('click', () => {
        section.expanded = !section.expanded;
        section.dispatchEvent(new Event('kit-section-toggle', { bubbles: true }));
    });
    section.setOverrides = (n) => {
        if (section.dataset.overrides === String(n)) return;
        count.textContent = n ? String(n) : '';
        count.hidden = !n;
        tooltip(count, n ? `${n} written here` : '');
        section.dataset.overrides = String(n);
    };
    section.setOverrides(options.overrides ?? 0);
    return section;
}

/** The sections inside a container, in document order. */
export const sectionsIn = (container: HTMLElement) =>
    [...container.querySelectorAll<HTMLElement>('.kit-section')] as KitSection[];
