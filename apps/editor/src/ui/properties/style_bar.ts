// The style bar at the top of Properties for text (the workspace design's Style): the style of the
// paragraphs selected, chosen to give each another; `+n`, the fields written on the paragraph itself;
// and its menu, which gives the same style to the story or the selected text, moves the
// paragraph's own fields into its style or into a new one, removes them, and opens Edit Style or
// New Style from Preset. Each is one command and one Undo step; a refusal shows on the bar's
// line.
import { showRead } from '../kit/field';
import { say } from '../../messages/say';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { type MenuItem, applyMenuItem, menuButton } from '../kit/menu';
import { selectField } from '../kit/select_field';
import type { UiContext } from '../shell/context';
import { committer, type Refusal } from './field_commit';
import type { ParagraphFacts } from './paragraph_facts';
import styleBarCss from './style_bar.css?text';
import { adoptSheet } from '../kit/adopt_sheet';

// Only lazily loaded parts use this, so the shell's style.css does not carry its sheet.
adoptSheet(styleBarCss);

/** Why the style bar cannot act on what is selected: Update Style and New Style read one
 * paragraph's own fields; a style, None and Clear Overrides act on every paragraph. */
const single = (facts: ParagraphFacts | null) =>
    facts?.blocked || (facts && facts.paragraphs !== 1 ? say('paragraph.select-one') : '');
/** Several paragraphs may write fields of their own though the first shown writes none. */
const clearable = (facts: ParagraphFacts | null) =>
    !!facts && !facts.blocked && (facts.paragraphs !== 1 || overrides(facts) > 0);

/** How many of the paragraph's fields it writes itself rather than takes from a style. */
const overrides = (facts: ParagraphFacts | null) => facts?.own.length ?? 0;

/** The items acting on the fields the paragraph writes itself: into its style, away, or into a
 * new style it then takes. */
function ownItems(facts: ParagraphFacts | null, run: (id: string) => void): MenuItem[] {
    const style = facts?.style ?? '';
    const own = overrides(facts);
    const ownReason = single(facts) || say('properties.no-overrides');
    return [
        {
            label: 'Update Style from Selection',
            test: 'style-bar.update-style',
            disabled: !style || !own || !!single(facts),
            reason: style ? ownReason : say('properties.no-style'),
            onSelect: () => run('paragraph.update-style'),
        },
        {
            label: 'Clear Overrides',
            test: 'style-bar.clear-overrides',
            disabled: !clearable(facts),
            reason: facts?.blocked || say('properties.no-overrides'),
            onSelect: () => run('paragraph.clear-overrides'),
        },
        {
            label: 'New Style from Selection…',
            test: 'style-bar.new-from-selection',
            disabled: !facts || !!single(facts),
            reason: single(facts) || say('text.no-caret'),
            onSelect: () => run('paragraph.new-style-dialog'),
        },
    ];
}

/** The menu's items for the paragraph shown: a scope needs the paragraph's one named style. */
function items(facts: ParagraphFacts | null, run: (id: string) => void): MenuItem[] {
    const style = facts?.style ?? '';
    const reason = say(
        !facts
            ? 'text.no-caret'
            : facts.style === null
              ? 'properties.mixed-styles'
              : 'properties.no-style',
    );
    return [
        {
            label: 'Apply to Story',
            test: 'style-bar.apply-story',
            disabled: !style,
            reason,
            onSelect: () => run('story.set-style'),
        },
        {
            label: 'Apply to Selected Text',
            test: 'style-bar.apply-selection',
            disabled: !style,
            reason,
            onSelect: () => run('text.set-style'),
        },
        'separator',
        ...ownItems(facts, run),
        'separator',
        {
            label: 'Edit Style…',
            test: 'style-bar.edit-style',
            disabled: !style,
            reason,
            onSelect: () => run('style.edit'),
        },
        {
            label: 'New Style from Preset…',
            test: 'style-bar.new-style',
            onSelect: () => run('style.new-from-preset'),
        },
    ];
}

type StyleField = ReturnType<typeof selectField>;

/** The select's choices (None, removing the style the paragraph names itself, then the named
 * styles) and the paragraphs' style. */
function showStyles(field: StyleField, facts: ParagraphFacts | null) {
    const names = facts?.styles ?? [];
    const options = [{ value: '', label: 'None' }, ...names.map((n) => ({ value: n, label: n }))];
    showRead(field.control, () => {
        field.setChoices(options);
        field.control.value = facts?.style ?? '';
        field.setMixed(!!facts && facts.style === null);
    });
    field.setDisabled(!facts || !!facts.blocked);
}

/** `+n`, hidden when the paragraph writes nothing itself. */
function showCount(count: HTMLElement, n: number) {
    count.hidden = !n;
    // Unchanged text is not written again: the bar keeps its nodes while typing.
    if (count.textContent !== `+${n}`) count.textContent = `+${n}`;
    count.title = `${n} ${n === 1 ? 'field is' : 'fields are'} written on this paragraph, not taken from its style`;
    count.setAttribute('aria-label', count.title);
}

export function styleBar(ui: UiContext, shown: () => ParagraphFacts | null, line: Refusal) {
    const commit = committer(ui, 'paragraph');
    const element = make('div', 'style-bar');
    // A refusal shows under the whole bar, tied to the style's select.
    const marked = {
        element,
        get control() {
            return field.control;
        },
    };
    const field = selectField({
        label: 'Style',
        test: 'style-bar.paragraph',
        choices: [],
        onChange: (style) => {
            const facts = shown();
            if (facts)
                commit(marked, 'paragraph.set-style', { style, document: facts.document }, line);
        },
    });
    const run = (id: string) => {
        const facts = shown();
        const style = facts?.style ?? '';
        const document = facts?.document ?? '';
        const arg =
            id === 'style.edit'
                ? style
                : id === 'style.new-from-preset' || id === 'paragraph.new-style-dialog'
                  ? undefined
                  : id === 'paragraph.update-style' || id === 'paragraph.clear-overrides'
                    ? { document }
                    : { style, document };
        commit(marked, id, arg, line);
    };
    const menu = menuButton({
        label: 'Style Actions',
        test: 'style-bar.menu',
        icon: 'panelMenu',
        iconOnly: true,
        variant: 'quiet',
        items: items(null, run),
    });
    field.element.classList.add('style-bar__field');
    const count = button({
        label: '',
        test: 'style-bar.overrides',
        variant: 'quiet',
        onClick: () => menu.trigger.click(),
    });
    count.classList.add('style-bar__count');
    element.append(field.element, count, menu);
    const show = (facts: ParagraphFacts | null) => {
        showStyles(field, facts);
        showCount(count, overrides(facts));
        const entries = menu.querySelectorAll<HTMLButtonElement>('.kit-menu__item');
        const shownItems = items(facts, run).filter((item) => item !== 'separator');
        shownItems.forEach((item, i) => applyMenuItem(entries[i]!, item));
    };
    return { element, show, clear: () => line.clear(marked) };
}
