// The Header and footer section's rows, by hook and label: its fields draw them, and Find reads
// them before the fields have loaded (header_footer_properties.ts).
import type { MarginField } from '../../edits/header_footer_facts';

export const MARGIN_FIELDS: readonly MarginField[] = ['header', 'footer'];

/** A field's rows: the value alone (slot 0), then its keys by page. */
export const MARGIN_ROWS = [
    { slot: 0, label: '' },
    { slot: 1, label: 'first page' },
    { slot: 2, label: 'left pages' },
    { slot: 3, label: 'right pages' },
    { slot: 4, label: 'other pages' },
] as const;

/** A field row's label: "Header", "Footer, first page"… */
export const marginRowLabel = (name: MarginField, label: string) =>
    `${name === 'header' ? 'Header' : 'Footer'}${label ? `, ${label}` : ''}`;

export const OWNER_LABEL = 'For';
export const FIRST_PAGE_LABEL = 'Different first page';
export const SIDES_LABEL = 'Different left and right pages';

/** Every row the section shows: the hook of its field and its label. */
export const headerFooterRows = (): { row: string; label: string }[] => [
    { row: 'header-footer.owner', label: OWNER_LABEL },
    ...MARGIN_ROWS.map(({ label }) => ({
        row: 'header-footer.header',
        label: marginRowLabel('header', label),
    })),
    ...MARGIN_ROWS.map(({ label }) => ({
        row: 'header-footer.footer',
        label: marginRowLabel('footer', label),
    })),
    { row: 'header-footer.first-page', label: FIRST_PAGE_LABEL },
    { row: 'header-footer.sides', label: SIDES_LABEL },
];
