// Properties for the page with nothing selected (LANGUAGE §7): the page's numbering, written on
// its producer (its own \page, or the paginate a generated page comes from), and for a
// paginate's page the paginate's page box. Each field commits on Enter or leaving it (a choice
// when chosen), one Undo step each; a refusal shows under the field that failed.
import { say } from '../../messages/say';
import { PAPERS } from '../../../host/protocol_constants.mjs';
import { make } from '../kit/dom';
import { type KitField, compactField, showRead, textField } from '../kit/field';
import { numberField } from '../kit/number_field';
import { panelSection } from '../kit/section';
import { selectField } from '../kit/select_field';
import { switchControl } from '../kit/switch';
import type { UiContext } from '../shell/context';
import { lengthField } from './length_field';
import {
    type Commit,
    committer,
    keepLastReading,
    type Marked,
    pairRow,
    refusal,
    showValue,
    turned,
} from './field_commit';
import { decorationFacts, decorationsSection } from './page_decorations';
import {
    PAGINATE_LENGTHS,
    type PageFacts,
    type PaginateLength,
    pageFacts,
    samePage,
} from './page_facts';

const NUMBERING = [
    { value: '', label: 'As before it' },
    { value: 'arabic', label: '1, 2, 3' },
    { value: 'roman', label: 'i, ii, iii' },
    { value: 'upper-roman', label: 'I, II, III' },
    { value: 'alpha', label: 'a, b, c' },
    { value: 'upper-alpha', label: 'A, B, C' },
    { value: 'symbols', label: '*, †, ‡' },
    { value: 'none', label: 'None' },
    { value: 'format', label: 'Format…' },
];
/** None, then the engine's named papers by their numbers, labelled. */
const PAPER_LABELS: Record<(typeof PAPERS)[number][0], string> = {
    a3: 'A3',
    a4: 'A4',
    a5: 'A5',
    a6: 'A6',
    b5: 'B5',
    letter: 'Letter',
    legal: 'Legal',
    tabloid: 'Tabloid',
};
const PAPER_CHOICES = [
    { value: '0', label: 'None' },
    ...PAPERS.map(([name], i) => ({ value: String(i + 1), label: PAPER_LABELS[name] })),
];
type TextLike = KitField<HTMLInputElement> & { value: string };

/** The page's numbering: its style or format and where its count starts. */
function numberingSection(commit: Commit, facts: () => PageFacts | null) {
    const section = panelSection({ title: 'Page', test: 'properties.page' });
    const owner = make('output', 'properties__value');
    const row = make('div', 'properties__row');
    row.append(make('span', 'properties__label', 'Numbering of'), owner);
    const line = make('p');
    line.dataset.test = 'page-numbering.error';
    const error = refusal(line);
    const write = (field: Marked, name: 'numbering' | 'start', value: string) => {
        const now = facts();
        if (now)
            commit(field, 'page.set-numbering', { owner: now.owner, field: name, value }, error);
    };
    const format: TextLike = textField({
        label: 'Format',
        placeholder: 'A-{n}',
        test: 'page-numbering.format',
        onCommit: (value) => write(format, 'numbering', value),
    });
    const style = selectField({
        label: 'Numbering',
        choices: NUMBERING,
        test: 'page-numbering.style',
        onChange: (value) => {
            format.element.hidden = value !== 'format';
            // The first choice, nothing written, removes the producer's `numbering:`.
            if (value !== 'format') write(style, 'numbering', value);
        },
    });
    const start: TextLike = textField({
        label: 'Start at',
        placeholder: 'continue',
        maxLength: 5,
        test: 'page-numbering.start',
        // An emptied field removes `start:`: the count continues.
        onCommit: (value) => write(start, 'start', value.trim()),
    });
    section.body.append(row, style.element, format.element, start.element, line);
    const show = (now: PageFacts | null) => {
        section.dataset.owner = now?.owner ?? '';
        owner.textContent = now?.ownerName ?? '';
        const why = now ? '' : say('properties.reading');
        for (const field of [style, format, start]) field.setDisabled(why);
        showRead(style.control, () => void (style.control.value = now?.numbering ?? ''));
        showValue(format, now?.format ?? '');
        format.element.hidden = style.control.value !== 'format';
        showValue(start, now?.start ?? '');
    };
    return { section, show };
}

/** A paginate's page box: its named paper, lengths, columns and column balance. */
function paginateSection(commit: Commit, facts: () => PageFacts | null) {
    const section = panelSection({ title: 'Text flow', test: 'properties.paginate' });
    const line = make('p');
    line.dataset.test = 'paginate.error';
    const error = refusal(line);
    const write = (field: Marked, name: string, value: string) => {
        const paginate = facts()?.paginate;
        if (paginate)
            commit(field, 'paginate.set', { paginate: paginate.id, field: name, value }, error);
    };
    const size = selectField({
        label: 'Paper',
        choices: PAPER_CHOICES,
        test: 'paginate.size',
        onChange: (value) => write(size, 'size', value),
    });
    const lengths = PAGINATE_LENGTHS.map(([name, label]) => {
        const field: TextLike = lengthField(
            { label, test: 'paginate.length', onCommit: (value) => write(field, name, value) },
            () => lengths.map(([, each]) => each.value),
        );
        field.element.dataset.testKey = name;
        return [name, field] as const;
    });
    const columns: TextLike = numberField({
        label: 'Columns',
        test: 'paginate.columns',
        onCommit: (value) => write(columns, 'columns', value),
    });
    const balance = switchControl({
        label: 'Balance the last page',
        test: 'paginate.balance',
        onChange: (on) => write(turned(balance, on), 'column-balance', String(on)),
    });
    section.body.append(size.element, ...lengthRows(lengths, columns), balance, line);
    const show = (now: PageFacts | null) => {
        const paginate = now?.paginate ?? null;
        section.hidden = !paginate;
        if (!paginate) return;
        showRead(size.control, () => void (size.control.value = paginate.size));
        for (const [name, field] of lengths)
            showValue(field, paginate.lengths[name as PaginateLength]);
        showValue(columns, paginate.columns);
        showRead(balance, () => void (balance.checked = paginate.balance));
    };
    return { section, show };
}

/** Each length's lead, shown in place of its label (still its name and tooltip). */
const LEADS: Readonly<Record<string, { icon: string } | string>> = {
    width: 'W',
    height: 'H',
    columns: { icon: 'columns' },
    gutter: { icon: 'gutter' },
    'margin.top': 'T',
    'margin.bottom': 'B',
    'margin.left': 'L',
    'margin.right': 'R',
    'bleed.top': 'T',
    'bleed.bottom': 'B',
    'bleed.left': 'L',
    'bleed.right': 'R',
};

/** The page box's lengths two to a row under their group's name: size, columns, margins and
 * bleed. */
function lengthRows(lengths: readonly (readonly [string, TextLike])[], columns: TextLike) {
    const fields = new Map<string, TextLike>([...lengths, ['columns', columns]]);
    for (const [name, field] of fields) compactField(field, LEADS[name]!);
    const pair = (a: string, b: string) => pairRow(fields.get(a)!.element, fields.get(b)!.element);
    const head = (text: string) => make('p', 'properties__group', text);
    return [
        pair('width', 'height'),
        pair('columns', 'gutter'),
        head('Margins'),
        pair('margin.top', 'margin.bottom'),
        pair('margin.left', 'margin.right'),
        head('Bleed'),
        pair('bleed.top', 'bleed.bottom'),
        pair('bleed.left', 'bleed.right'),
    ];
}

interface PageProperties {
    readonly root: HTMLElement;
    destroy(): void;
}

export function createPageProperties(ui: UiContext): PageProperties {
    const root = make('div', 'properties');
    const commit = committer(ui);
    let facts: PageFacts | null = null;
    const now = () => facts;
    const numbering = numberingSection(commit, now);
    const paginate = paginateSection(commit, now);
    const decorations = decorationsSection(commit);
    root.append(numbering.section, paginate.section, decorations.section);
    const watches = [
        ui.store.watch(
            pageFacts,
            keepLastReading(ui, (next: PageFacts | null) => {
                facts = next;
                numbering.show(next);
                paginate.show(next);
            }),
            samePage,
        ),
        ui.store.watch(
            decorationFacts,
            keepLastReading(ui, decorations.show),
            (a, b) => JSON.stringify(a) === JSON.stringify(b),
        ),
        ui.events.on('show-decorations', () => decorations.open()),
    ];
    return { root, destroy: () => watches.forEach((stop) => stop()) };
}
