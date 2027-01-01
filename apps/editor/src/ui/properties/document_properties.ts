// Properties with nothing selected (docs/EDITOR_APP.md "GUI controls"): the document's identity,
// its text defaults, its hyphenation exceptions and its paper and output. Each field is written into \document when it is
// committed (Enter or leaving it), one Undo step each, and a refusal shows under the field that
// failed.
import { say } from '../../messages/say';
import { button } from '../kit/button';
import { make } from '../kit/dom';
import { type KitTextField, textField } from '../kit/field';
import { numberField } from '../kit/number_field';
import { panelSection } from '../kit/section';
import type { UiContext } from '../shell/context';
import type { IdentityField } from '../../protocol';
import { type DocumentFacts, documentFacts, sameFacts } from './document_facts';
import { exceptionsSection } from './exceptions_section';
import { type Commit, committer, refusal, showValue } from './field_commit';

type Field = KitTextField;
interface Bound {
    readonly field: Field;
    readonly fact: keyof DocumentFacts;
}
/** What a field calls with the value it commits. */
type OnCommit = (value: string) => void;
type FieldSpec = [(onCommit: OnCommit) => Field, keyof DocumentFacts, IdentityField];

/** Fields of a section, each bound to a fact and the \document field it writes, with the
 * section's refusal line. */
function bindFields(commit: Commit, errorLine: HTMLElement, fields: FieldSpec[]) {
    const error = refusal(errorLine);
    return fields.map(([create, fact, name]): Bound => {
        const field: Field = create((value) =>
            commit(field, 'document.set-property', { field: name, value }, error),
        );
        return { field, fact };
    });
}

function fieldSection(title: string, errorLine: HTMLElement, commit: Commit, fields: FieldSpec[]) {
    const section = panelSection({ title });
    const bound = bindFields(commit, errorLine, fields);
    section.body.append(...bound.map((b) => b.field.element), errorLine);
    return { section, bound };
}

function identitySection(commit: Commit) {
    const error = make('p');
    error.dataset.test = 'identity.error';
    const text = { maxLength: 256 };
    return fieldSection('Document', error, commit, [
        [
            (onCommit) => textField({ ...text, label: 'Title', test: 'identity.title', onCommit }),
            'title',
            'title',
        ],
        [
            (onCommit) =>
                textField({ ...text, label: 'Author', test: 'identity.author', onCommit }),
            'author',
            'author',
        ],
        [
            (onCommit) =>
                textField({
                    ...text,
                    label: 'Description',
                    test: 'identity.description',
                    onCommit,
                }),
            'description',
            'description',
        ],
        [
            (onCommit) =>
                textField({
                    ...text,
                    label: 'Keywords',
                    placeholder: 'river, survey',
                    test: 'identity.keywords',
                    onCommit,
                }),
            'keywords',
            'keywords',
        ],
    ]);
}

function textDefaultsSection(commit: Commit) {
    const error = make('p');
    error.dataset.test = 'baseline-grid.error';
    const grid = { unit: 'pt' };
    return fieldSection('Text defaults', error, commit, [
        [
            (onCommit) =>
                numberField({
                    ...grid,
                    label: 'Baseline grid',
                    test: 'baseline-grid.increment',
                    onCommit,
                }),
            'gridIncrement',
            'baseline-grid',
        ],
        [
            (onCommit) =>
                numberField({
                    ...grid,
                    label: 'Grid start',
                    test: 'baseline-grid.start',
                    onCommit,
                }),
            'gridStart',
            'baseline-grid-start',
        ],
    ]);
}

/** The CMYK profile: an ICC file the project then holds, named by \document(cmyk-profile:). */
function profileRow(ui: UiContext) {
    const profile = make('output', 'properties__value', 'Device CMYK');
    profile.dataset.test = 'identity.cmyk-profile';
    const file = make('input');
    file.type = 'file';
    file.accept = '.icc,.icm';
    file.hidden = true;
    file.dataset.test = 'identity.cmyk-profile-file';
    const error = make('p', 'properties__refusal');
    error.setAttribute('role', 'alert');
    const choose = button({
        label: 'Choose File…',
        test: 'identity.cmyk-profile-choose',
        title: 'A CMYK ICC profile: the project keeps its file and \\document(cmyk-profile:) names it',
        onClick: () => file.click(),
    });
    file.addEventListener('change', () => {
        const chosen = file.files?.[0];
        file.value = '';
        if (!chosen) return;
        error.textContent = '';
        void ui.commands.run('document.set-cmyk-profile', chosen).then((outcome) => {
            if (outcome.kind === 'refused') error.textContent = outcome.reason;
        });
    });
    const row = make('div', 'properties__row');
    row.append(make('span', 'properties__label', 'CMYK profile'), profile, choose);
    return { elements: [row, file, error], profile, choose };
}

/** Paper and output: the paper colour under every page, the slug, and the CMYK profile. */
function outputSection(ui: UiContext, commit: Commit) {
    const section = panelSection({ title: 'Paper and output' });
    const error = make('p');
    error.dataset.test = 'identity.paper-error';
    const bound = bindFields(commit, error, [
        [
            (onCommit) =>
                textField({
                    label: 'Paper colour',
                    placeholder: 'white',
                    maxLength: 63,
                    test: 'identity.paper',
                    onCommit,
                }),
            'paper',
            'paper',
        ],
        [
            (onCommit) =>
                numberField({ label: 'Slug', unit: 'in', test: 'identity.slug', onCommit }),
            'slug',
            'slug',
        ],
    ]);
    const profile = profileRow(ui);
    section.body.append(...bound.map((b) => b.field.element), error, ...profile.elements);
    return { section, bound, profile: profile.profile, choose: profile.choose };
}

/** Writes the document's facts into the fields; a field being edited keeps what is typed. With
 * no reading the fields keep the last one, waiting (one being typed in keeps the focus). */
function show(
    bound: Bound[],
    output: ReturnType<typeof outputSection>,
    facts: DocumentFacts | null,
) {
    const why = facts ? '' : say('properties.reading');
    for (const { field, fact } of bound) {
        field.setDisabled(why);
        if (facts) showValue(field, facts[fact]);
    }
    if (facts) output.profile.textContent = facts.cmykProfile || 'Device CMYK';
    output.choose.setDisabled(why);
}

interface DocumentProperties {
    readonly root: HTMLElement;
    destroy(): void;
}

export function createDocumentProperties(ui: UiContext): DocumentProperties {
    const root = make('div', 'properties');
    const commit = committer(ui);
    const identity = identitySection(commit);
    const defaults = textDefaultsSection(commit);
    const exceptions = exceptionsSection(ui, commit);
    const output = outputSection(ui, commit);
    root.append(identity.section, defaults.section, exceptions.section, output.section);
    const bound = [...identity.bound, ...defaults.bound, ...output.bound];
    const unwatch = ui.store.watch(documentFacts, (facts) => show(bound, output, facts), sameFacts);
    const destroy = () => {
        unwatch();
        exceptions.destroy();
    };
    return { root, destroy };
}
