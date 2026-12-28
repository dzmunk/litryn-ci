// The Language lists' datalist (Edit Style, Properties › Composition): the release's languages,
// each with what it gives, refreshed with their offline marks each time the field is entered
// or pressed (edits/languages.ts).
import { heldLanguages, languageLabel, type ReleaseLanguage } from '../../edits/languages';
import { make, uid } from '../kit/dom';

/** Gives `control` a list of the release's languages, marked where the browser app holds them. */
export function languageList(control: HTMLElement, languages: () => readonly ReleaseLanguage[]) {
    const list = make('datalist');
    list.id = uid('languages');
    const fill = (held: ReadonlySet<string> | null) =>
        list.replaceChildren(
            ...languages().map((language) => {
                const option = make('option', undefined, languageLabel(language, held));
                option.value = language.tag;
                return option;
            }),
        );
    fill(null);
    // A press on the field while it keeps the focus (after a commit) opens its list too.
    for (const entered of ['focus', 'pointerdown'])
        control.addEventListener(entered, () => void heldLanguages().then(fill));
    control.setAttribute('list', list.id);
    return list;
}
