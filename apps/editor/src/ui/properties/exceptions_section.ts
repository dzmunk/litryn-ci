// Properties › Hyphenation exceptions (nothing selected; LANGUAGE §6): one field per language the
// document's `hyphenate-exceptions:` lists, its words as written, separated by commas. Committing
// a field writes that language's list into \document, one Undo step; an empty one removes the
// language. Add language gives another language a field, offering the release's languages.
import { say } from '../../messages/say';
import type { EditorState } from '../../state/slices';
import { make } from '../kit/dom';
import { type KitTextField, textField } from '../kit/field';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import { type Commit, type Refusal, refusal, showValue } from './field_commit';
import { languageList } from './language_list';

interface Exception {
    readonly language: string;
    /** Its words as Properties shows them, `tide-way, harbour-master`. */
    readonly words: string;
}

/** The document's exceptions, in source order, or null before its graph is read. */
function listedExceptions(state: EditorState): readonly Exception[] | null {
    const read = state.model.publishing;
    if (!read || read.key.document !== state.session.document || read.graph.outcome !== 0)
        return null;
    return (read.graph.identity?.exceptions ?? []).map(({ language, words }) => ({
        language,
        words: words.join(', '),
    }));
}

const sameExceptions = (a: readonly Exception[] | null, b: readonly Exception[] | null) =>
    a === b ||
    (!!a &&
        !!b &&
        a.length === b.length &&
        a.every((e, k) => e.language === b[k]!.language && e.words === b[k]!.words));

// A language tag of any length (LANGUAGE §6): a letter, then letters, digits or hyphens.
const TAG = /^[A-Za-z][A-Za-z0-9-]*$/;

/** The languages' fields, in their order: each commits its language's words. */
function languageFields(commit: Commit, error: Refusal) {
    const rows = make('div');
    const fields = new Map<string, KitTextField>();
    const field = (language: string) => {
        const known = fields.get(language);
        if (known) return known;
        const made: KitTextField = textField({
            label: language,
            placeholder: 'tide-way, harbour-master',
            test: 'exceptions.words',
            onCommit: (words) =>
                commit(made, 'document.set-exceptions', { language, words }, error),
        });
        made.element.dataset.testKey = language;
        fields.set(language, made);
        return made;
    };
    /** One field per language, kept by its language and placed in order in place: a field moves
     * only when out of place, and the one with the focus is never removed or moved under the
     * person (it stays, last, until they leave it). The listed ones show their words. */
    const render = (languages: readonly string[], listed: readonly Exception[]) => {
        const focused = [...fields].find(([, f]) => f.element.contains(document.activeElement));
        const order =
            focused && !languages.includes(focused[0]) ? [...languages, focused[0]] : languages;
        for (const [language, f] of fields)
            if (!order.includes(language)) {
                f.element.remove();
                fields.delete(language);
            }
        let at = rows.firstElementChild;
        for (const language of order) {
            const element = field(language).element;
            if (element === at) at = at.nextElementSibling;
            else rows.insertBefore(element, at);
        }
        for (const e of listed) showValue(field(e.language), e.words);
    };
    return { rows, field, render, all: () => [...fields.values()] };
}

export function exceptionsSection(ui: UiContext, commit: Commit) {
    const section = panelSection({ title: 'Hyphenation exceptions' });
    const line = make('p');
    line.dataset.test = 'exceptions.error';
    const error = refusal(line);
    const languages = languageFields(commit, error);
    // Languages Add language named that the document does not list yet.
    const added: string[] = [];
    let listed: readonly Exception[] = [];
    const render = () =>
        languages.render(
            [
                ...listed.map((e) => e.language),
                ...added.filter((l) => !listed.some((e) => e.language === l)),
            ],
            listed,
        );
    const add = textField({
        label: 'Add language',
        placeholder: 'en-us',
        test: 'exceptions.language',
        onCommit: (value) => {
            const language = value.trim();
            if (!language) return;
            if (!TAG.test(language)) return error.show(add, say('commands.language-tag'));
            error.clear(add);
            add.value = '';
            if (!added.includes(language)) added.push(language);
            render();
            languages.field(language).control.focus();
        },
    });
    add.row.append(languageList(add.control, () => ui.store.get().session.languages));
    section.body.append(languages.rows, add.element, line);
    const destroy = ui.store.watch(
        listedExceptions,
        (exceptions) => {
            // With no reading the rows stay as last read, waiting (a field being typed in keeps
            // the focus, kit/field.ts); a reading replaces them in place.
            const why = exceptions ? '' : say('properties.reading');
            for (const f of [...languages.all(), add]) f.setDisabled(why);
            if (!exceptions) return;
            listed = exceptions;
            // A language once listed needs Add language again after it is removed.
            for (const e of listed)
                if (added.includes(e.language)) added.splice(added.indexOf(e.language), 1);
            render();
        },
        sameExceptions,
    );
    return { section, destroy };
}
